/*
 * libtpms-v3.so - the whole software-only TPMS chain, inside bds.
 *
 * v1 listened. v2 spoke (LE queries, then a passive scan). v3 finishes the
 * job: it connects to the THACO TPMS box over Bluetooth LE, turns on its
 * notifications, asks it to start streaming, and turns the frames into the
 * very lines the ESP32 bridge would have sent - so the daemon, the decoder
 * and the whole screen that already exist work unchanged.
 *
 * It is still the same transparent HCI multiplexer as v2: bds keeps its own
 * byte stream, exactly, and only what belongs to us is taken out of it.
 * v3 adds the harder half of that - an LE connection of our own means ACL
 * packets and flow-control events in bds's stream that we must claim, and
 * in one case REWRITE (see rewrite_ncp).
 *
 *      bds  <--(everything of bds's, byte for byte)-->  our hooks  <--> UART
 *                                                          |
 *          our commands, our replies, our advertising reports, our
 *          connection's ACL traffic, and our share of the credit events
 *                                                          |
 *                   F/H/A/B lines --> /tmp/tpms/tpms.fifo --> tpmsd.lua
 *                                 --> /tmp/tpms/data.json --> tpms.js
 *
 * STAGES, each one gated on the one before:
 *
 *   A shadow     parse the stream, pass everything through unchanged. No
 *                behaviour change at all; it proves the parser is in sync.
 *   B zero-RF    ask the chip the LE questions (buffer size, features,
 *                states). Questions only, the radio is not used.
 *   C scan       passive scan, low duty, in bounded rounds, for the box's
 *                name (CX5-/TTC) or its FFE0 service - or a VIETMAP TW50,
 *                by its name "Vietmap TPMS" (../TW50.md).
 *   D connect    LE_Create_Connection to the box found in C, at a gentle
 *                connection interval so the phone's classic link is barely
 *                affected.
 *   E att        find FFE1 by discovery, switch its notifications on, wait,
 *                then write "BLE" to start the stream (../PROTOCOL.md).
 *                A TW50: FFE2's notifications on, nothing written.
 *   F run        notifications -> "F <hex>" lines ("V" from a TW50), with
 *                "H up" heartbeats, for a bounded time, then disconnect
 *                cleanly.
 *
 * SENSORS: while it scans, the advertising data of anything that looks like
 * a TPMS sensor broadcasting its own readings (no receiver box: see
 * tpms_like) goes to the daemon unchanged as "A <addr> <rssi> <hex>", and
 * stay mode sends "H scan" once a second meanwhile, so the daemon keeps its
 * file fresh. Nothing is decoded here and nothing is connected to: brands
 * are tpmsd.lua's business, outside bds. A box (CX5-/TTC/FFE0, or a TW50)
 * is never an A line.
 *
 * ABORT: any surprise - an unparseable byte, a missing or failed reply, an
 * ATT error, a short write, a full buffer - permanently stops us for this
 * boot, flushes every held byte to bds and reverts to pure pass-through.
 * On the way out it still tries to disable any scan and drop any connection
 * of ours, because leaving those live would keep feeding bds events it
 * never asked for.
 *
 * TPMS_V3_STOP picks how far to go: "query", "scan", "connect" or "all"
 * (default). The flow-control rewrite is INERT until a connection of ours
 * exists, so "scan" behaves exactly as v2 did.
 *
 * PRIVACY (as v1/v2): bds's payload bytes are never logged - only packet
 * type, opcode/event code and length. The raw stream carries pairing link
 * keys and phonebook data. Our own packets are logged in full. Other
 * people's advertisers are reduced to a 16-bit hash and a signal level; the
 * box's full address is used in memory to connect but never written down.
 * A TPMS sensor's address goes to the fifo (RAM, read by the daemon, which
 * needs it to tell the four tyres apart) and never to the log.
 *
 * Safety, the owner's two hard rules:
 *   - never a bootloop: loaded only by the self-disabling wrapper
 *     (tpms-v3.sh), which stops preloading after 5 starts by itself
 *   - smallest footprint: wrapper + this .so, no threads, no malloc, one
 *     try-lock on the receive side (never waited on by a non-blocking
 *     read), every hook forwards to the real libc call and returns its
 *     result and errno unchanged - except that select()/poll() report the
 *     uart readable only when a read will return bytes, which is the
 *     contract bds's reader depends on (see uart_prefill)
 *
 * Env knobs - PC TESTS ONLY, except TPMS_V3_STOP which tpms-v3.sh sets:
 *   TPMS_UART       uart to watch              (default /dev/ttymxc3)
 *   TPMS_LOG        log file      (default /tmp/tpms/v3.log - RAM, never
 *                   flash; the wrapper copies it to /data_persist every
 *                   30 s, tpms-v3.sh copies it to the stick and deletes it)
 *   TPMS_FIFO       line output for tpmsd.lua  (default /tmp/tpms/tpms.fifo)
 *   TPMS_V3_ARMMS   ms after uart open before speaking        (60000)
 *   TPMS_V3_SWALLOW reads that may be all ours before we give up (2000)
 *   TPMS_V3_QUIETMS ms of no bds uart traffic required         (3000)
 *   TPMS_V3_SCANMS  one scan window                            (8000)
 *   TPMS_V3_GAPMS   gap between scan rounds                   (30000)
 *   TPMS_V3_ROUNDS  scan rounds before giving up       (3; 0 = no limit)
 *   TPMS_V3_RUNMS   how long to stay connected  (180000; 0 = for good,
 *                   which is what a permanent install wants: "stay mode",
 *                   where a dropped or silent link is closed and the box
 *                   looked for again, and frames are logged on change)
 *   TPMS_V3_STALLMS stay mode: no frame this long = start again (30000)
 *   TPMS_V3_STOP    query | scan | connect | all               (all)
 *   TPMS_V3_TAG     tag line in the log (test isolation)
 *
 * Build (car) - GNU cross gcc ONLY (an lld-linked build crashed bds):
 *   arm-linux-gnueabi-gcc -shared -fPIC -O2 -s -fno-stack-protector \
 *       -o libtpms-v3.so v3.c -ldl
 *
 * Copyright (c) 2026 Dang Khoa (dangkhoa116). All rights reserved.
 * SPDX-License-Identifier: LicenseRef-Proprietary
 */

#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>          /* FILE, for the fopen hook - no stdio call is
                             * ever made from this library except the real
                             * fopen, reached through dlsym */
#include <stdlib.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <time.h>
#include <unistd.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/uio.h>

/* The car's glibc is 2.11. Toolchains on glibc 2.34+ bind dlsym to
 * GLIBC_2.34, where libdl moved into libc, and the car's loader would refuse
 * the library; the GLIBC_2.4 dlsym is still exported, so take that one. */
#if defined(__arm__) && defined(__PIC__) && !defined(TPMS_V3_UNIT)
__asm__(".symver dlsym,dlsym@GLIBC_2.4");
#endif

#define LOG_DIR      "/tmp/tpms"
/* Everything this library writes goes to /tmp, which is RAM. Trip 14b
 * (10 Oct 2026) is why: on its second boot bds stood still for 86 s at the
 * end of radio init - sm's 45 s start timeout fired - and the log's shape
 * says one of bds's own threads sat inside our log write to /data_persist
 * (eMMC) that whole time: the last line before the gap is the one being
 * written, nothing ticked, and 6 ms after it returned bds had sent its
 * HCI_Reset. A write to flash can wait on the journal for as long as the
 * flash likes; bds cannot. The wrapper - a separate process - copies these
 * files to /data_persist every 30 s, so a trip still survives the power
 * cycle it ends with, minus at most the last 30 s. */
#define LOG_DEFAULT  "/tmp/tpms/v3.log"
#define LOG_FALLBACK "/tmp/tpms/v3b.log"
#define FIFO_DEFAULT "/tmp/tpms/tpms.fifo"
#define LOG_CAP      (4 * 1024 * 1024)
#define MAX_UART_FDS 4

#define PKT_MAX      1100
#define OUT_MAX      8192
#define RD_MAX       2048
#define L2_MAX       256
#define CC_TIMEOUT   3000            /* ms for a command reply             */
#define CONN_TIMEOUT 12000           /* ms for LE_Connection_Complete      */
#define ATT_TIMEOUT  5000            /* ms for an ATT response             */
#define HB_MS        1000            /* heartbeat line period              */
#define MIN_PACKETS  20
#define ALIVE_MS     10000u          /* proof-of-life line for the watchdog */
#define POLL_CAP     250             /* longest we ever wait inside read() */
#define SWALLOW_MAX  2000            /* consecutive all-ours reads allowed */
#define OWN_GAP_MS   200             /* between two commands of our own    */
#define TXPOLL_MS    100             /* longest we ever wait to write      */
#define LOG_TRIES    16              /* partial log writes we will finish  */
#define BDS_LOG_MAX  150             /* lines of bds's own traffic we log   */
#define PULSE_MS     2000            /* how often the pulse file is rewritten */
#define PULSE_LEN    96              /* fixed width, so a rewrite leaves no tail */
#define PULSE_PATH   "/tmp/tpms/v3.pulse"
#define MUTE_PATH    "/tmp/tpms/v3.mute"
#define SEEN_MAX     64

/* The radio's two service-pack files, as named in BdsConfiguration.xml:
 *   patchFile=    the init script, downloaded after every HCI_Reset
 *   wbsPatchFile= the wideband-speech add-on, downloaded on demand
 * Mazda's init script carries no BLE firmware, which is why the controller
 * refuses Write LE Host Support with 0x11. TI's own generic service pack for
 * the same ROM (TIInit_10.6.15.bts, Quattro 6.0.15) ends with a BLE FW block
 * that loads the chip's BLE Cortex from 0x1b00bc. tools/bts-splice.py merges
 * that block into the car's own script; we hand bds the result instead, so
 * nothing on the read-only rootfs changes and removing the preload undoes it.
 * A .bts is a RAM patch re-downloaded after every reset: nothing is flashed.
 *
 * The catch is that the AVPR add-on writes 0x1b0000-0x1b781e - the SAME RAM
 * the BLE core lives in. If bds downloads it for a wideband call, the BLE
 * firmware underneath us is gone. We see that file being opened before the
 * download starts, and that is our cue to stand down. */
#define PATCH_PATH   "/jci/bds/TI128x_INIT.bts"
#define WBS_PATH     "/jci/bds/TI128x_AVPR.bts"

/* HCI opcodes we may send */
/* Shared with bds, so claimed only while we wait for our own reply. */
#define OP_EXT_FEATURES   0x1004     /* Read Local Extended Features       */
#define OP_LOCAL_CMDS     0x1002     /* Read Local Supported Commands      */
#define OP_WRITE_LE_HOST  0x0C6D     /* Write LE Host Support              */
/* TI vendor command. In TI's own BLE add-on it is the FIRST thing sent,
 * under the comment "#LE Enable", with 01 01; the block ends with 01 00
 * under "#RESET BLE". We do not know its semantics - the two parameter
 * values are not simply on and off - but whether this ROM accepts the
 * command at all is the cheapest useful question in the whole route, and
 * it needs no change to any file on the car. Like Write LE Host Support,
 * anything it sets dies with the HCI_Reset bds sends on every start. */
#define OP_VS_LE_ENABLE   0xFD5B
/* HCI_VS_Write_Memory_Block - every service-pack patch write is one of these,
 * and each one is answered with a status we can count. */
#define OP_WRITE_MEM      0xFF05

#define OP_LE_EVENT_MASK  0x2001
#define OP_LE_BUF_SIZE    0x2002
#define OP_LE_FEATURES    0x2003
#define OP_LE_SCAN_PARAMS 0x200B
#define OP_LE_SCAN_ENABLE 0x200C
#define OP_LE_CREATE_CONN 0x200D
#define OP_LE_CONN_CANCEL 0x200E
#define OP_LE_STATES      0x201C
#define OP_DISCONNECT     0x0406     /* shared with bds: claimed narrowly */

extern const char *gnu_get_libc_version(void);

static int (*real_open)(const char *, int, ...);
/* The service pack is NOT read with open(). libjcibds.so, which holds the
 * patchFile= string from BdsConfiguration.xml, imports exactly fopen and
 * fclose and nothing else; libbluego.so's only open() call is BGUART_Open,
 * the UART. So the swap has to happen here or it does not happen at all. */
static FILE *(*real_fopen)(const char *, const char *);
static FILE *(*real_fopen64)(const char *, const char *);
static int (*real_close)(int);
static ssize_t (*real_read)(int, void *, size_t);
static ssize_t (*real_read_chk)(int, void *, size_t, size_t);
static ssize_t (*real_write)(int, const void *, size_t);
static ssize_t (*real_writev)(int, const struct iovec *, int);
static int (*real_poll)(struct pollfd *, nfds_t, int);
static int (*real_fcntl)(int, int, ...);
static int (*real_select)(int, fd_set *, fd_set *, fd_set *, struct timeval *);
typedef int (*select_fn)(int, fd_set *, fd_set *, fd_set *, struct timeval *);

static volatile int  ready, starting, active = 1, cap_hit;
static int  uart_fd[MAX_UART_FDS];
static int  uart_fd_n;
static int  the_uart = -1;
static int  log_fd = -1;
static int  fifo_fd = -1;
static volatile long log_size;
static int log_moved;                /* the log has already been re-opened */
static int rw_mode_logged;           /* the fd's blocking mode is in the log */
/* Four trips in a row have done exactly one thing and then gone completely
 * quiet - no more log lines at all, not even the 10 s proof of life. Two
 * explanations fit and the log cannot tell them apart, because one of them IS
 * the log failing: either the library is still being called and can no longer
 * write, or it is no longer being called. So this counter is kept in a file of
 * its own, rewritten in place from the tick, with a single write that goes
 * nowhere near emit() and does not look at `active`. If it keeps climbing while
 * the log is frozen, the library is alive and mute. If it freezes too, our
 * hooks have stopped being entered. */
static int pulse_fd = -1;
static unsigned long pulse_n;
static uint64_t pulse_at;
static uint64_t last_own_tx;         /* when we last wrote a command       */
/* Every trip's log has died at about 16 kB, and the bulk of it is one line
 * per packet of bds's OWN traffic - which is the part we need least. Trips 7
 * and 9 both went quiet the moment they needed to write past that point, and
 * trips 6 and 8 only looked clean because they aborted before reaching it.
 * So stop logging bds's packets after this many; they are counted either
 * way, and our own traffic, the arming and every status still go in. */
static unsigned long bds_log_max = BDS_LOG_MAX;
static unsigned long bds_logged;
static int bds_log_capped;
static const char *uart_path = "/dev/ttymxc3";
static const char *log_path  = LOG_DEFAULT;
static const char *fifo_path = FIFO_DEFAULT;

/* the BLE service-pack swap (see PATCH_PATH above) */
static const char *patch_path = PATCH_PATH;
static const char *wbs_path   = WBS_PATH;
static const char *bts_path;         /* our spliced script; NULL = swap off */
static int bts_served;               /* bds really read ours, not Mazda's   */
static int wbs_seen;                 /* the BLE core's RAM has been reused  */

/* A census of the service pack's memory writes, counted off bds's own
 * stream. The one open question of this whole route splits in two: does the
 * chip ACCEPT the BLE patch, and does LE then turn on? The first half is
 * directly measurable and we were throwing it away. Every 0xFF05
 * HCI_VS_Write_Memory_Block comes back as a command complete with a status
 * byte; bds sends 121 of them from Mazda's pack and 188 from the spliced one,
 * so a spliced boot that reports 188 accepted has proved the chip takes the
 * BLE block, whatever happens to LE afterwards. These are counters, not log
 * lines, so the 150-line traffic cap cannot hide them. */
static unsigned long ff05_seen, ff05_ok, ff05_bad;
static unsigned long ff05_bad_at;    /* which write first came back non-zero */
static unsigned char ff05_bad_st;    /* and with what status                */
static uint64_t ff05_last_ms;        /* when the count last moved            */
static int ff05_said;                /* the census is in the log            */
/* Every other vendor command of the init script, and HCI_Reset, by opcode and
 * status only (never a payload). The 150-line traffic cap ends before the BLE
 * block, so on 10 Oct we could not see the chip's answer to the block's own
 * 0xFD5B LE Enable - the one reply that says whether the BLE core came up.
 * Hardware Error events go in too: a chip that faults after the block is a
 * different answer from one that just says no. */
#define VS_LOG_MAX 48
static unsigned vs_logged;
/* A run of identical replies is one line: trip 13's pack sends 0xFD97 over
 * thirty times in a row, which used up the whole list before the BLE block's
 * 0xFD5B came along. Hardware errors have their own allowance. */
static uint16_t vs_last_op;
static unsigned char vs_last_st;
static unsigned vs_repeat;
#define HW_LOG_MAX 8
static unsigned hw_logged;
static void ff05_final(const char *why);
#define FF05_SETTLE 2000             /* quiet this long = the download is over */

static unsigned long arm_ms = 60000, quiet_ms = 3000;
/* the runaway-read guard's limit. A knob only so the tests can reach it:
 * a single read can carry many packets, so driving 2000 all-ours reads
 * from outside would mean 2000 separately trickled writes. */
static unsigned long swallow_max = SWALLOW_MAX;
static unsigned long scan_ms = 8000, gap_ms = 30000, run_ms = 180000;
static int rounds_max = 3;            /* 0 = no limit */
/* Stay mode: run_ms 0, the installed add-on. The run never ends, so it has
 * to survive what a 3-minute trip never meets: the link dropping, the box
 * going quiet, and hours of frames. A dropped or silent link is closed and
 * the box looked for again; frames are logged only when they change. */
static int stay;
static unsigned long stall_ms = 30000;   /* no frame this long = start again */
static unsigned long relink_ms = 5000;  /* first look again after a drop */
#define RELINK_MAX  200              /* per bds start, then stand down      */
#define D_LOG_MAX   300              /* sighting lines in stay mode         */
static unsigned relinks, d_logged;
static int stall_leave;
/* After a drop the box's address is still known, so the controller is asked
 * to connect to it straight away: LE Create Connection runs the controller's
 * own scan for that one address, 30 ms in every 60, where our rounds listen
 * 15 ms in every 320 and then rest. Trips on 18-20 Oct 2026 lost the box for
 * 50 s to minutes after each drop that way. A direct try that fails sends the
 * next look back to scanning, in case the box came back under a new address. */
static int have_addr, direct_try, direct_failed;
static int conn_cancel_sent;         /* LE Create Connection Cancel is out */
static uint64_t conn_cancel_ms;
/* the connect timed out and the cancel waits for the controller to have
 * room: a command of bds's still unanswered holds its command slot */
static int conn_cancel_due;
static uint64_t conn_cancel_due_ms;
#define CANCEL_POLL_MS 200            /* how often a waiting cancel looks  */
/* the same wait for our Disconnect: a drop of a link of ours used to go out
 * at once, on top of a command of bds's that had not been answered yet */
static int leave_due;
static uint64_t leave_due_ms;
/* The first rounds of every look come relink_ms apart, not gap_ms: about a
 * minute of near-continuous looking before the long rests. */
#define FAST_ROUNDS 6
static unsigned fast_rounds = FAST_ROUNDS;
static uint64_t stall_leave_ms, run_from;
static unsigned char last_logged[2][9];
static void relink(void);
static int stop_after = 3;           /* 0 query, 1 scan, 2 connect, 3 all */
static int active_scan;             /* opt-in: request scan responses */

/* Trip 6 (4 Oct) found the chip answering our first LE command with 0x0C,
 * Command Disallowed, and the same log says why: in 272 commands bds never
 * writes LE Host Support (0x0C6D) and never sends an LE opcode at all, so
 * the controller's LE Supported (Host) bit is clear and it is entitled to
 * refuse us. These decide whether we set that bit ourselves. HCI Reset
 * clears it again and bds sends Reset on every start, so nothing we do
 * here outlives the bds we are inside. */
static int le_host_knob = 1;         /* TPMS_V3_LEHOST: may we set it?     */
static int le_first;                 /* TPMS_V3_LEFIRST: write it first     */
/* TPMS_V3_ONESHOT: stand down after the first answer, whatever it is. Every
 * trip that spoke a second time (7, 9, 10 and 10 Oct) froze right after its
 * first exchange - the pulse on 10 Oct proved the hooks stopped being entered
 * - while the two that stopped after one (8, 11) ran clean. Until that is
 * understood, the question worth a trip is asked in the shape that works. */
static int one_shot;
static int le_simul;                 /* TPMS_V3_LESIMUL: second parameter  */
static int le_host_bit = -1;         /* what page 1 said; -1 = unread      */
static int le_host_written;          /* we have set it during this run     */
/* TPMS_V3_VSLE: ask the chip for TI's own "LE Enable" vendor command. The
 * add-on turned out to be a patch set, not a firmware image, so the BLE
 * code is in this ROM and 0xFD5B is how TI's script reaches for it. This
 * finds out whether the ROM knows the command, with no file on the car
 * changed at all - much cheaper than swapping the service pack to ask. */
static int vsle;                     /* may we send it?                    */
static int vsle_ok;                  /* the chip accepted it               */

/* ------------------------------------------------------------- time/log */

#if defined(__arm__)
/* the cross libc versions clock_gettime GLIBC_2.17; the car's 2.11 loader
 * would refuse it, so call the kernel directly (ARM EABI nr 263) */
static int tp_clock_gettime(int clk, struct timespec *ts)
{
    register long r0 __asm__("r0") = clk;
    register long r1 __asm__("r1") = (long)ts;
    register long r7 __asm__("r7") = 263;
    __asm__ volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r7) : "memory");
    return (int)r0;
}
#else
#define tp_clock_gettime clock_gettime
#endif

#ifdef TPMS_V3_UNIT
/* test_v3_unit.c drives the clock by hand, so the timeout, scan-window and
 * heartbeat paths can be tested without waiting for them. The real
 * tp_clock_gettime above is still compiled, and tested directly. */
static uint64_t fake_now = 1000;
static uint64_t now_ms(void) { return fake_now; }
#else
static uint64_t now_ms(void)
{
    struct timespec ts;
    tp_clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000u + ts.tv_nsec / 1000000u;
}
#endif

static const char HEX[] = "0123456789abcdef";

static void emit(const char *buf, unsigned len)
{
    unsigned done = 0;
    int tries = 0;

    if (!active || !ready) return;
    if (log_size + (long)len > LOG_CAP) {
        if (__sync_bool_compare_and_swap(&cap_hit, 0, 1)) {
            const char full[] = "log full, v3 stops logging\n";
            real_write(log_fd, full, sizeof full - 1);
        }
        active = 0;
        return;
    }
    /* Trip 7's log stopped dead in the middle of a run and the library went
     * quiet with it. A short write used to be fatal: one partial write - and
     * a signal arriving mid-write is enough to cause one - switched the whole
     * library off, silently. From outside, a log that stops growing cannot be
     * told apart from a wedged bds, so the watchdog killed a bds that may
     * well have been healthy. Finish the line instead. */
    while (done < len && tries++ < LOG_TRIES) {
        ssize_t w = real_write(log_fd, buf + done, len - done);
        if (w > 0) { done += (unsigned)w; continue; }
        if (w < 0 && errno == EINTR) continue;
        break;
    }
    if (done) __sync_add_and_fetch(&log_size, (long)done);
    if (done == len) return;

    /* The log itself has failed. Try the fallback path once, so the trip
     * still comes home with evidence; if even that cannot be written, stop
     * acting - with no log we have no business touching the chip. */
    if (!log_moved && real_open) {
        int fd;
        log_moved = 1;
        fd = real_open(LOG_FALLBACK, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC,
                       0644);
        if (fd >= 0) {
            static const char note[] =
                "# log moved here: the first log stopped taking writes\n";
            /* The old descriptor is abandoned, not closed. It stopped
             * taking writes for a reason we cannot see from in here, and if
             * the reason is that it is no longer ours - bds re-using the
             * number - closing it would take something of bds's with it.
             * One leaked descriptor per bds is nothing; that risk is not. */
            log_fd = fd;
            log_size = 0;
            real_write(log_fd, note, sizeof note - 1);
            real_write(log_fd, buf, len);
            log_size = (long)(sizeof note - 1 + len);
            return;
        }
    }
    /* Out of ways to say anything. Leave one byte behind that does not need
     * the log, so the next report can tell "the library went mute" from "the
     * library stopped being called". */
    if (real_open) {
        int fd = real_open(MUTE_PATH,
                           O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
        if (fd >= 0) {
            real_write(fd, "the log stopped taking writes\n", 30);
            if (real_close) real_close(fd);
        }
    }
    active = 0;
}

static unsigned put_ts(char *buf, unsigned o)
{
    uint64_t ms = now_ms();
    uint32_t sec = (uint32_t)(ms / 1000), msec = (uint32_t)(ms % 1000);
    char tmp[12]; unsigned t = 0;

    if (!sec) tmp[t++] = '0';
    while (sec && t < 10) { tmp[t++] = '0' + sec % 10; sec /= 10; }
    while (t) buf[o++] = tmp[--t];
    buf[o++] = '.';
    buf[o++] = '0' + (msec / 100);
    buf[o++] = '0' + ((msec / 10) % 10);
    buf[o++] = '0' + (msec % 10);
    buf[o++] = ' ';
    return o;
}

static unsigned put_str(char *buf, unsigned o, unsigned cap, const char *s)
{
    while (s && *s && o < cap - 1) buf[o++] = *s++;
    return o;
}

static unsigned put_u(char *buf, unsigned o, unsigned cap, unsigned long v)
{
    char tmp[24]; unsigned t = 0;
    if (!v) tmp[t++] = '0';
    while (v && t < sizeof tmp) { tmp[t++] = (char)('0' + v % 10); v /= 10; }
    while (t && o < cap - 1) buf[o++] = tmp[--t];
    return o;
}

static unsigned put_hex8(char *buf, unsigned o, unsigned cap, unsigned v)
{
    if (o + 2 >= cap) return o;
    buf[o++] = HEX[(v >> 4) & 0xf];
    buf[o++] = HEX[v & 0xf];
    return o;
}

static unsigned put_hex16(char *buf, unsigned o, unsigned cap, unsigned v)
{
    o = put_hex8(buf, o, cap, v >> 8);
    return put_hex8(buf, o, cap, v);
}

static void emit_mark(const char *s)
{
    char buf[224];
    unsigned o = put_ts(buf, 0);
    buf[o++] = '#'; buf[o++] = ' ';
    o = put_str(buf, o, sizeof buf, s);
    buf[o++] = '\n';
    emit(buf, o);
}

static void emit_mark2(const char *s, const char *s2)
{
    char buf[224];
    unsigned o = put_ts(buf, 0);
    buf[o++] = '#'; buf[o++] = ' ';
    o = put_str(buf, o, sizeof buf, s);
    o = put_str(buf, o, sizeof buf, s2);
    buf[o++] = '\n';
    emit(buf, o);
}

static void emit_mark_u(const char *s, unsigned long v)
{
    char buf[224];
    unsigned o = put_ts(buf, 0);
    buf[o++] = '#'; buf[o++] = ' ';
    o = put_str(buf, o, sizeof buf, s);
    o = put_u(buf, o, sizeof buf, v);
    buf[o++] = '\n';
    emit(buf, o);
}

static void emit_line(const char *label, const char *val)
{
    char buf[224];
    unsigned o = put_str(buf, 0, sizeof buf, label);
    o = put_str(buf, o, sizeof buf, val);
    buf[o++] = '\n';
    emit(buf, o);
}

static void emit_count(const char *name, unsigned long v)
{
    char buf[224];
    unsigned o = put_str(buf, 0, sizeof buf, name);
    o = put_str(buf, o, sizeof buf, " ");
    o = put_u(buf, o, sizeof buf, v);
    buf[o++] = '\n';
    emit(buf, o);
}

/* True while bds's own traffic is still worth a line each. Counted, not
 * timed, so a busy stack and a quiet one both get the same first 150. */
static int log_bds_line(void)
{
    if (bds_logged < bds_log_max) { bds_logged++; return 1; }
    return 0;
}

/* bytes [hide_from, hide_to) are written as xx */
static void emit_pkt_hiding(const char *tag, const unsigned char *p, unsigned n,
                            unsigned hide_from, unsigned hide_to)
{
    char buf[352];
    unsigned o = put_ts(buf, 0), i;
    o = put_str(buf, o, sizeof buf, tag);
    for (i = 0; i < n && o + 3 < sizeof buf; i++) {
        buf[o++] = ' ';
        if (i >= hide_from && i < hide_to) { buf[o++] = 'x'; buf[o++] = 'x'; }
        else o = put_hex8(buf, o, sizeof buf, p[i]);
    }
    buf[o++] = '\n';
    emit(buf, o);
}

static void emit_pkt(const char *tag, const unsigned char *p, unsigned n)
{
    emit_pkt_hiding(tag, p, n, 0, 0);
}

/* ------------------------------------------------------------- counters */

static unsigned long n_evt, n_acl, n_sco, n_cmd_bds;
static unsigned long rx_in_bytes, rx_out_bytes, n_swallowed;
static unsigned long n_reports, n_frames, n_fifo_drop, n_ncp_rewrite, n_sensor_lines;
static volatile int filt_fail;
static int  bds_outstanding;
static uint64_t last_bds_io, uart_open_ms, last_frame_ms, last_hb_ms;

/* HCI_Disconnect (0x0406) is the one command both bds and we send. Its
 * replies come back in the order the commands went out, so who is owed the
 * next one is a queue, kept apart from st: a reply that comes after we
 * stopped waiting for it is still ours, and must neither reach bds nor be
 * counted as the answer to a command of bds's. */
#define DISC_Q_MAX   8
#define DISC_OURS_MS 30000            /* an answer this late is not coming */
static unsigned char disc_q[DISC_Q_MAX];   /* 1 = ours, 0 = bds's */
static uint64_t disc_q_ms[DISC_Q_MAX];
static unsigned disc_q_n;

static unsigned char rx_pkt[PKT_MAX];
static unsigned rx_len, rx_need;
static unsigned char tx_pkt[PKT_MAX];
static unsigned tx_len, tx_need;
static int tx_lost;

/* ------------------------------------------------------------ uart fds */

static int uart_add(int fd)
{
    int i;
    for (i = 0; i < uart_fd_n; i++) if (uart_fd[i] == fd) return 1;
    if (uart_fd_n < MAX_UART_FDS) { uart_fd[uart_fd_n++] = fd; return 1; }
    return 0;
}

static void uart_del(int fd)
{
    int i, w = 0;
    for (i = 0; i < uart_fd_n; i++)
        if (uart_fd[i] != fd) uart_fd[w++] = uart_fd[i];
    uart_fd_n = w;
}

static int uart_is(int fd)
{
    int i;
    for (i = 0; i < uart_fd_n; i++) if (uart_fd[i] == fd) return 1;
    return 0;
}

static int path_eq(const char *path, const char *want)
{
    const char *a = path, *b = want;
    if (!path || !want || !*want) return 0;
    while (*a && *a == *b) { a++; b++; }
    return *a == 0 && *b == 0;
}

static int path_is_uart(const char *path) { return path_eq(path, uart_path); }

/* Is this an open of the radio's init script that we should answer with the
 * spliced one? Read-only opens only: we never stand in front of a write. */
static int want_bts(const char *path, int readonly)
{
    return bts_path && readonly && path_eq(path, patch_path);
}

/* stdio mode strings: "r" and "rb" are ours, anything with w, a or + is not */
static int mode_readonly(const char *m)
{
    if (!m || *m != 'r') return 0;
    while (*m) { if (*m == '+' || *m == 'w' || *m == 'a') return 0; m++; }
    return 1;
}

/* --------------------------------------------------------------- state */

enum { S_SHADOW = 0, S_WAITCC, S_GAP, S_WAITCONN, S_WAITATT, S_RUN,
       S_DONE, S_FAIL };
static int st = S_SHADOW;

/* The command sequence, in the order it is walked. The ST_HS_* steps come
 * first: they find out whether the controller will talk LE to a host at
 * all, and switch it on if it will not. Everything from ST_LE_MASK down is
 * what trips 5 and 6 already ran. */
enum {
    ST_HS_READ = 0,      /* Read Local Extended Features, page 1          */
    ST_CMDS_READ,        /* Read Local Supported Commands                 */
    ST_VSLE,             /* TI "LE Enable" vendor command, if asked for    */
    ST_HS_WRITE,         /* Write LE Host Support, if we are allowed to    */
    ST_HS_CHECK,         /* read page 1 again and prove the bit moved      */
    ST_LE_MASK,
    ST_LE_BUF,
    ST_LE_FEAT,
    ST_LE_STATES,
    ST_SCAN_OFF0,        /* make sure nothing is scanning before we start  */
    ST_SCAN_PARAMS,
    ST_SCAN_ON,
    ST_SCAN_OFF,
    ST_CONNECT,
    ST_LEAVE
};

static int step = ST_HS_READ;        /* HCI command sequence position     */
static int inj_round;
static uint16_t inj_op;
static int inj_expect_status;        /* this step answers with 0x0F       */
static uint64_t inj_sent_ms, scan_until, round_at, run_until, att_sent_ms;
static int le_claim, scan_on, disable_sent;

/* the box, found by scanning */
static int box_found;
static unsigned char box_addr[6];
static unsigned char box_addr_type;
static signed char box_rssi;
/* Devices that connected but turned out not to be a box of ours (no FFE1
 * that notifies, no FFE4, no TW50 FFE2), kept in RAM for this bds start so
 * the next rounds pass them over. Never written to the log. */
#define SKIP_MAX 8
static unsigned char skip_addr[SKIP_MAX][6];
static unsigned skip_n;

/* our LE connection */
static int our_handle = -1;
static int conn_made;                /* we have had a connection this boot */

/* ATT discovery */
enum { A_CHARS = 0, A_DESC, A_CCCD, A_PAUSE, A_START, A_DONE, A_SERVICES };
static int att_step;
static uint16_t att_scan_from = 0x0001;
static uint16_t ffe1_val, ffe1_cccd;
/* Prefer the existing THACO path. ICAR FFE4 is a fallback only after the
 * characteristic list ends; never write THACO's ASCII BLE to that handle. */
static uint16_t icar_val, icar_desc_end, icar_desc_from;
static int icar_profile;
/* VIETMAP TW50 (../TW50.md): picked by its name only. Its notifications
 * come on FFE2; FFE1 is its command input, so nothing is written there. */
static int box_vm, tw50_profile;

/* Initial selection from the wrapper. Runtime requests live in tmpfs only. */
static int discovery, pinned, named_thaco;
static const char *control_path;
static char live_id[17]="0000000000000000", request_id[17], request_mode[16], resume_mode[15];
static int switching, restored, default_active, active_refused, pin_parked;
static uint64_t control_at, scan_expires;
#define CONTROL_MS 500
#define DISCOVERY_MS 120000
static unsigned char target[6], target_type;
static char want_profile; /* a=identify, i=ICAR, t=THACO, v=TW50 */
static unsigned link_epoch;
static const char *pin_error;
static uint16_t svc_from, svc_end, desc_from, desc_end;
static struct stream_candidate { uint16_t val, end; int duplicate; } streams[3];
static int has_writer;

static int pin_parse(const char *v)
{
    unsigned i;
    if (!v || (v[0] != '0' && v[0] != '1')) return 0;
    if (v[1]!='a' && v[1]!='i' && v[1]!='t' && v[1]!='v') return 0;
    target_type = (unsigned char)(v[0]-'0');
    want_profile = v[1];
    for (i=0; i<12; i++) {
        char c = v[i+2];
        unsigned d;
        if (c>='0' && c<='9') d = c-'0';
        else if (c>='a' && c<='f') d = c-'a'+10;
        else return 0;
        if (i&1) target[5-i/2] |= (unsigned char)d;
        else target[5-i/2] = (unsigned char)(d<<4);
    }
    return !v[14] && (!target_type || (target[5]&0xc0)==0xc0);
}

static int pin_match(const unsigned char *a, unsigned type)
{
    unsigned i;
    if (type != target_type) return 0;
    for (i=0;i<6;i++) if (a[i]!=target[i]) return 0;
    return 1;
}
#define TW50_STALL_MS 300000UL       /* sensors report rarely when parked */
/* Accept the Bluetooth base UUID in either ATT encoding. Never match a
 * vendor UUID merely because two of its bytes happen to contain FFE*. */
static int uuid16_is(const unsigned char *p, unsigned n, uint16_t uuid)
{
    static const unsigned char base[12] = {
        0xfb,0x34,0x9b,0x5f,0x80,0x00,0x00,0x80,0x00,0x10,0x00,0x00
    };
    unsigned i;
    if (n == 2) return p[0] == (uuid & 255) && p[1] == (uuid >> 8);
    if (n != 16 || p[12] != (uuid & 255) || p[13] != (uuid >> 8) || p[14] || p[15]) return 0;
    for (i = 0; i < 12; i++) if (p[i] != base[i]) return 0;
    return 1;
}
static uint64_t att_pause_until;

/* ------------------------------------------------- bytes held for bds */

static unsigned char out_buf[OUT_MAX];
static unsigned out_head, out_tail;

static unsigned out_len(void) { return out_tail - out_head; }

static void out_push(const unsigned char *p, unsigned n)
{
    if (out_tail + n > OUT_MAX) {
        filt_fail = 1;
        emit_mark("OUT BUFFER FULL - bytes dropped");
        ff05_final("out buffer full");
        n = OUT_MAX - out_tail;
    }
    while (n--) out_buf[out_tail++] = *p++;
}

static unsigned out_take(unsigned char *dst, unsigned cap)
{
    unsigned n = out_len(), i;
    if (n > cap) n = cap;
    for (i = 0; i < n; i++) dst[i] = out_buf[out_head + i];
    out_head += n;
    if (out_head == out_tail) out_head = out_tail = 0;
    rx_out_bytes += n;
    return n;
}

static int rx_invariant(void)
{
    return rx_in_bytes == rx_out_bytes + n_swallowed + out_len() + rx_len;
}

/* ------------------------------------------------------- our own writing */

/* A whole HCI packet in ONE write(): the tty layer holds atomic_write_lock
 * for a write, so a small complete packet can never be interleaved with a
 * write from one of bds's threads. */
/* The trip-5 rule cuts both ways, and the write side was missed: a write to
 * a BLOCKING fd waits as long as the controller's flow control says, with no
 * bound at all, and it waits with bds stopped inside our hook. So ask poll
 * first, spend at most TXPOLL_MS on the whole command, and give up rather
 * than hold bds. Giving up aborts us, which is the safe outcome. Without
 * poll we do not write at all (bootstrap resolves it before we ever arm). */
static void disc_pop(void)
{
    unsigned i;
    if (!disc_q_n) return;
    for (i = 1; i < disc_q_n; i++) { disc_q[i - 1] = disc_q[i]; disc_q_ms[i - 1] = disc_q_ms[i]; }
    disc_q_n--;
}

static void disc_push(int ours)
{
    if (disc_q_n == DISC_Q_MAX) disc_pop();   /* the oldest is long answered */
    disc_q[disc_q_n] = (unsigned char)(ours ? 1 : 0);
    disc_q_ms[disc_q_n] = now_ms();
    disc_q_n++;
}

/* Is the next Disconnect reply ours? One of ours that was never answered
 * would otherwise take the reply to bds's next Disconnect, so after
 * DISC_OURS_MS it is forgotten. */
static int disc_next_is_ours(void)
{
    uint64_t now = now_ms();
    while (disc_q_n && disc_q[0] && now - disc_q_ms[0] > DISC_OURS_MS)
        disc_pop();
    return disc_q_n && disc_q[0];
}

/* Whose Disconnect reply comes next is the order the commands reached the
 * wire, so a write and the note of whose it was must be one step. bds's
 * threads write through our write()/writev() hooks while one of ours may be
 * writing from inside a read or select hook - review of 24 Oct 2026: wire
 * [ours, bds], queue [bds, ours] - so both sides hold tx_busy across the
 * write and the note. Ours holds it at most TXPOLL_MS, less than a bds
 * thread waits for it (LOCK_WAIT_MS); a bds thread that still finds it
 * taken writes anyway rather than wait longer. Held across our whole
 * command, it also keeps a write of bds's out of the middle of a partial
 * one. The reader takes and drops it before it reads a reply (tx_settle),
 * so the note is always in before the answer. GCC builtins, as for rx_busy. */
#define LOCK_WAIT_MS 200
static volatile int tx_busy;
static int tx_trylock(void) { return __sync_lock_test_and_set(&tx_busy, 1) == 0; }
static void tx_unlock(void) { __sync_lock_release(&tx_busy); }
/* until `end`, and never more than `naps` naps of 1 ms, whatever the clock.
 * The nap is poll's, as nap_1ms's; bootstrap has resolved it by now. */
static int tx_lock_until(uint64_t end, unsigned naps)
{
    if (tx_trylock()) return 1;
    while (naps-- && now_ms() < end) {
        if (real_poll) real_poll(NULL, 0, 1);
        if (tx_trylock()) return 1;
    }
    return 0;
}

static int uart_send(const unsigned char *p, unsigned n)
{
    unsigned done = 0;
    uint64_t give_up;

    if (the_uart < 0 || !real_write || !real_poll) return 0;
    give_up = now_ms() + TXPOLL_MS;
    if (!tx_lock_until(give_up, TXPOLL_MS)) return 0;
    while (done < n) {
        struct pollfd pf;
        uint64_t now = now_ms();
        ssize_t w;

        if (now > give_up) break;
        pf.fd = the_uart; pf.events = POLLOUT; pf.revents = 0;
        if (real_poll(&pf, 1, (int)(give_up - now)) <= 0) break;
        if (!(pf.revents & POLLOUT)) break;
        w = real_write(the_uart, p + done, n - done);
        if (w > 0) done += (unsigned)w;
        else if (w < 0 && errno == EINTR) continue;
        else break;
    }
    if (done != n) { tx_unlock(); return 0; }
    last_own_tx = now_ms();
    if (n >= 3 && p[0] == 0x01 && p[1] == 0x06 && p[2] == 0x04) disc_push(1);
    tx_unlock();
    return 1;
}

/* ------------------------------------------------- lines for the daemon */

/* The fifo is opened non-blocking and written non-blocking: if the daemon
 * is not running, or is slow, we drop the line. Blocking here would stall
 * a bds thread, which must never happen. */
static void fifo_try_open(void)
{
    if (fifo_fd >= 0 || !real_open) return;
    fifo_fd = real_open(fifo_path, O_WRONLY | O_NONBLOCK | O_CLOEXEC, 0);
}

static void fifo_line(const char *s, unsigned n)
{
    ssize_t w;
    char tagged[256];
    unsigned i, o;
    fifo_try_open();
    if (fifo_fd < 0) { n_fifo_drop++; return; }
    /* A lost heartbeat must not relabel the next reading. One atomic write. */
    if (control_path && *s!='R') {
        o=put_str(tagged,0,sizeof tagged,"X ");
        o=put_str(tagged,o,sizeof tagged,live_id);
        o=put_str(tagged,o,sizeof tagged,restored ? " back " : " live ");
        if (n>sizeof tagged-o) { n_fifo_drop++; return; }
        for (i=0;i<n;i++) tagged[o++]=s[i];
        s=tagged; n=o;
    }
    w = real_write(fifo_fd, s, n);
    if (w == (ssize_t)n) return;
    n_fifo_drop++;
    if (w < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
        real_close(fifo_fd);              /* reader gone: try again later */
        fifo_fd = -1;
    }
}

/* Each pinned frame carries its own generation, including after FIFO loss. */
static unsigned link_prefix(char *buf, unsigned cap)
{
    unsigned o;
    if (!pinned) return 0;
    buf[0]='K'; buf[1]=' ';
    o=put_u(buf,2,cap,link_epoch);
    buf[o++]=' ';
    return o;
}

/* "F <hex>\n" - exactly what the ESP32 bridge sends, so tpmsd.lua needs no
 * change beyond accepting a fifo instead of a serial port */
static void emit_frame(const unsigned char *p, unsigned n)
{
    char buf[160];
    unsigned o = link_prefix(buf, sizeof buf), i;
    buf[o++] = icar_profile ? 'C' : (tw50_profile ? 'V' : 'F'); buf[o++] = ' ';
    for (i = 0; i < n && o + 3 < sizeof buf; i++)
        o = put_hex8(buf, o, sizeof buf, p[i]);
    buf[o++] = '\n';
    n_frames++;
    last_frame_ms = now_ms();
    fifo_line(buf, o);
    /* stay mode: the box repeats the same two frames five times a second
     * for hours, so only a change goes into the log */
    if (stay && n == 9 && p[0] == 0x55 && p[1] == 0xAA &&
        (p[3] == 0x11 || (p[2] == 0x77 && p[3] == 0x88))) {
        unsigned char *l = last_logged[p[3] == 0x11 ? 0 : 1];
        unsigned i, same = 1;
        for (i = 0; i < 9; i++) if (l[i] != p[i]) { same = 0; l[i] = p[i]; }
        if (same) return;
    }
    if (!pinned) emit_pkt("N", p, n); /* no raw data from a manually chosen peer */
}

static void emit_hb(const char *state)
{
    char buf[96];
    unsigned o = 0;
    uint64_t now = now_ms();
    long age = last_frame_ms ? (long)(now - last_frame_ms) : -1;

    if (control_path) {
        o=put_str(buf,0,sizeof buf,"R ");
        o=put_str(buf,o,sizeof buf,live_id);
        o=put_str(buf,o,sizeof buf,(st==S_FAIL || st==S_DONE || wbs_seen || tx_lost) ?
            " off\n" : restored ? " back\n" : " live\n");
        fifo_line(buf,o);
    }
    if (discovery) {
        o=put_str(buf,0,sizeof buf, active_scan ? "J active " : "J passive ");
        o=put_u(buf,o,sizeof buf,(unsigned)inj_round);
        buf[o++]='\n';
        fifo_line(buf,o);
    }
    o=link_prefix(buf,sizeof buf);
    if (pinned) {
        const char *phase = pin_error ? pin_error :
            ((st==S_FAIL || st==S_DONE) ? "error" : our_handle<0 ? "search" :
             att_step!=A_DONE ? "gatt" : icar_profile ? "icar" : tw50_profile ? "tw50" : "thaco");
        o=put_str(buf,o,sizeof buf,phase);
        buf[o++]=' ';
    }
    buf[o++] = 'H'; buf[o++] = ' ';
    o = put_str(buf, o, sizeof buf, state);
    buf[o++] = ' ';
    if (age < 0) { buf[o++] = '-'; buf[o++] = '1'; }
    else o = put_u(buf, o, sizeof buf, (unsigned long)age);
    buf[o++] = ' ';
    if (box_rssi < 0) {
        buf[o++] = '-';
        o = put_u(buf, o, sizeof buf, (unsigned long)(-box_rssi));
    } else {
        buf[o++] = '0';
    }
    buf[o++] = '\n';
    last_hb_ms = now;
    fifo_line(buf, o);
}

/* ------------------------------------------------------------ abort path */

static void inj_abort(const char *why)
{
    if (st == S_FAIL) return;
    st = S_FAIL;
    emit_mark2("ABORT ", why);
    if (scan_on && !disable_sent) {
        static const unsigned char off[] = { 0x01, 0x0C, 0x20, 0x02, 0x00, 0x00 };
        disable_sent = 1;
        scan_on = 0;
        if (uart_send(off, sizeof off)) emit_mark("abort: scan disable sent");
        else emit_mark("abort: scan disable FAILED to send");
    }
    if (our_handle >= 0) {
        unsigned char d[7];
        d[0] = 0x01; d[1] = 0x06; d[2] = 0x04; d[3] = 0x03;
        d[4] = (unsigned char)(our_handle & 0xff);
        d[5] = (unsigned char)((our_handle >> 8) & 0x0f);
        d[6] = 0x13;                       /* remote user terminated */
        if (uart_send(d, sizeof d)) emit_mark("abort: disconnect sent");
        else emit_mark("abort: disconnect FAILED to send");
        /* keep claiming this handle's traffic until the controller confirms */
    }
    emit_hb("absent");
}

/* The wideband-speech add-on writes 0x1b0000-0x1b781e, which is exactly
 * where the BLE core's firmware lives. Once bds has this file open the
 * download is moments away, so this is the last point at which our link is
 * still ours to close. Called from both open() and fopen(). */
static void wbs_standdown(void)
{
    if (wbs_seen) return;
    wbs_seen = 1;
    if (!ready) return;
    emit_mark("wbs patch opened: the BLE core's RAM is being reused");
    if ((scan_on || our_handle >= 0) && st != S_FAIL)
        inj_abort("wbs patch load");
    else if (st != S_FAIL && st != S_DONE)
        emit_mark("standing down before the download");
}

/* ------------------------------------------------------ advertising data */

static unsigned short hash16(const unsigned char *p, unsigned n)
{
    unsigned h = 0x811c;
    while (n--) { h ^= *p++; h = (h * 0x0193) & 0xffff; }
    return (unsigned short)h;
}

static unsigned short seen[SEEN_MAX];
static unsigned seen_n;

static int seen_add(unsigned short h)
{
    unsigned i;
    for (i = 0; i < seen_n; i++) if (seen[i] == h) return 0;
    if (seen_n < SEEN_MAX) seen[seen_n++] = h;
    return 1;
}

static int ci_contains(const unsigned char *s, unsigned n, const char *needle)
{
    unsigned i, j;
    for (i = 0; i < n; i++) {
        for (j = 0; needle[j]; j++) {
            unsigned char a, b;
            if (i + j >= n) break;
            a = s[i + j];
            b = (unsigned char)needle[j];
            if (a >= 'A' && a <= 'Z') a = (unsigned char)(a + 32);
            if (a != b) break;
        }
        if (!needle[j]) return 1;
    }
    return 0;
}

static void ad_scan(const unsigned char *d, unsigned n,
                    const unsigned char **name, unsigned *nlen, int *ffe0)
{
    unsigned i = 0;
    *name = 0; *nlen = 0; *ffe0 = 0;
    while (i < n) {
        unsigned len = d[i], type;
        if (!len || i + 1 + len > n) break;
        type = d[i + 1];
        if ((type == 0x08 || type == 0x09) && !*name) {
            *name = d + i + 2;
            *nlen = len - 1;
        } else if (type == 0x06 || type == 0x07) {
            unsigned k;
            for (k = 0; k + 16 <= len - 1; k += 16)
                if (uuid16_is(d + i + 2 + k, 16, 0xffe0)) *ffe0 = 1;
        } else if (type == 0x02 || type == 0x03) {
            unsigned k;
            for (k = 0; k + 1 < len; k += 2)
                if (d[i + 2 + k] == 0xE0 && d[i + 3 + k] == 0xFF) *ffe0 = 1;
        }
        i += len + 1;
    }
}

/* Does this advertiser look like a TPMS sensor that broadcasts its own
 * readings? Only the published signatures, so other people's phones and
 * watches never reach the fifo:
 *   - a name with "TPMS" in it (the TP630 family's "TPMS1_..."), or exactly
 *     "BR" (the sensors with service 0x27A5),
 *   - the 16-bit service 0x27A5,
 *   - manufacturer data 00 01 + 16 bytes (ZEEPIN / TP630: id, pressure,
 *     temperature, battery, alarm),
 *   - an iBeacon (02 15) with the VIETMAP BT10 / Malide TPMS proximity UUID
 *     858c8986-eb10-41b2-b39e-81bf7734b6eb, any company number, the way the
 *     VIETMAP Live app's Malide SDK takes it.
 * The decoding is tpmsd.lua's. */
static const unsigned char VIETMAP_UUID[16] = {
    0x85, 0x8c, 0x89, 0x86, 0xeb, 0x10, 0x41, 0xb2,
    0xb3, 0x9e, 0x81, 0xbf, 0x77, 0x34, 0xb6, 0xeb
};
/* the VIETMAP BT10 sensor's iBeacon (../VIETMAP.md) */
static int bt10_beacon(const unsigned char *d, unsigned n)
{
    unsigned i = 0, k;
    while (i < n) {
        unsigned len = d[i];
        if (!len || i + 1 + len > n) break;
        if (d[i + 1] == 0xFF && len == 26 && d[i + 4] == 0x02 && d[i + 5] == 0x15) {
            for (k = 0; k < 16 && d[i + 6 + k] == VIETMAP_UUID[k]; k++) {}
            if (k == 16) return 1;
        }
        i += len + 1;
    }
    return 0;
}

static int tpms_like(const unsigned char *d, unsigned n)
{
    unsigned i = 0;
    while (i < n) {
        unsigned len = d[i], type, k;
        if (!len || i + 1 + len > n) break;
        type = d[i + 1];
        if (type == 0x08 || type == 0x09) {
            if (ci_contains(d + i + 2, len - 1, "tpms")) return 1;
            if (len == 3 && d[i + 2] == 'B' && d[i + 3] == 'R') return 1;
        } else if (type == 0x02 || type == 0x03) {
            for (k = 0; k + 1 < len; k += 2)
                if (d[i + 2 + k] == 0xA5 && d[i + 3 + k] == 0x27) return 1;
        } else if (type == 0x06 || type == 0x07) {
            for (k = 0; k + 16 <= len - 1; k += 16)
                if (uuid16_is(d + i + 2 + k, 16, 0x27a5)) return 1;
        } else if (type == 0xFF) {
            if (len == 19 && d[i + 2] == 0x00 && d[i + 3] == 0x01) return 1;
            if (len == 26 && d[i + 4] == 0x02 && d[i + 5] == 0x15) {
                for (k = 0; k < 16 && d[i + 6 + k] == VIETMAP_UUID[k]; k++) {}
                if (k == 16) return 1;
            }
        }
        i += len + 1;
    }
    return 0;
}

/* 70mai T01/T02 receiver: four wheel records in AD 0xff. One T01 captured
 * on a PC used company 0059 (../fixtures/70mai-t01-real-2026-10-27.json);
 * one receiver does not settle every model's. Require the embedded
 * MAC to match the advertiser and a complete, bounded payload instead of
 * guessing a company ID or forwarding every manufacturer's data. This
 * also works when the name is only in an unrequested scan response. */
static int mai_like(const unsigned char *d, unsigned n, const unsigned char *addr)
{
    unsigned i = 0;
    while (i < n) {
        unsigned len = d[i];
        if (!len || i + 1 + len > n) return 0;
        if (d[i + 1] == 0xff && len >= 25 && len <= 28) {
            unsigned k;
            for (k = 0; k < 6 && d[i + 4 + k] == addr[k]; k++) {}
            if (k == 6) return 1;
        }
        i += len + 1;
    }
    return 0;
}

/* A = individual sensor, B = candidate 70mai receiver. Addresses are
 * most significant byte first, as phones show them, FIFO only. */
static void emit_adv(char tag, const unsigned char *addr, signed char rssi,
                     const unsigned char *d, unsigned n)
{
    char buf[112];
    unsigned o = 0, i;
    buf[o++] = tag; buf[o++] = ' ';
    for (i = 0; i < 6; i++) o = put_hex8(buf, o, sizeof buf, addr[5 - i]);
    buf[o++] = ' ';
    if (rssi < 0) { buf[o++] = '-'; o = put_u(buf, o, sizeof buf, (unsigned long)(-rssi)); }
    else o = put_u(buf, o, sizeof buf, (unsigned long)rssi);
    buf[o++] = ' ';
    for (i = 0; i < n && o + 3 < sizeof buf; i++) o = put_hex8(buf, o, sizeof buf, d[i]);
    buf[o++] = '\n';
    n_sensor_lines++;
    fifo_line(buf, o);
}

static int skipped(const unsigned char *addr)
{
    unsigned i, k;
    for (i = 0; i < skip_n && i < SKIP_MAX; i++) {
        for (k = 0; k < 6 && skip_addr[i][k] == addr[k]; k++) {}
        if (k == 6) return 1;
    }
    return 0;
}

/* Bound the extra FIFO traffic even in crowded car parks. Coalesce
 * repeats for one second, separately for advertising and scan responses. */
static void discover_ad(const unsigned char *r, unsigned n, signed char rssi, char kind)
{
    static struct { unsigned char addr[6], type, event; } seen_ad[48];
    static unsigned count;
    static uint64_t until;
    uint64_t now = now_ms();
    char b[128];
    unsigned i,j,o;
    if (n>31 || r[0]>4 || r[1]>1) return;
    if (now>=until) { count=0; until=now+1000; }
    if (count>=48) return;
    for (i=0;i<count;i++) {
        if (seen_ad[i].type!=r[1] || seen_ad[i].event!=r[0]) continue;
        for (j=0;j<6 && seen_ad[i].addr[j]==r[j+2];j++) {}
        if (j==6) return;
    }
    seen_ad[count].type=r[1]; seen_ad[count].event=r[0];
    for (j=0;j<6;j++) seen_ad[count].addr[j]=r[j+2];
    count++;
    b[0]='D'; b[1]=' ';
    o=put_u(b,2,sizeof b,(unsigned)inj_round+1);
    b[o++]=' '; b[o++]=(char)('0'+r[1]); b[o++]=' ';
    for (j=0;j<6;j++) o=put_hex8(b,o,sizeof b,r[7-j]);
    b[o++]=' '; b[o++]=(char)('0'+r[0]); b[o++]=' ';
    if (rssi<0) b[o++]='-';
    o=put_u(b,o,sizeof b,(unsigned long)(rssi<0 ? -rssi : rssi));
    b[o++]=' '; b[o++]=kind; b[o++]=' ';
    for (j=0;j<n;j++) o=put_hex8(b,o,sizeof b,r[9+j]);
    b[o++]='\n';
    fifo_line(b,o);
}

static void log_report(const unsigned char *r, unsigned n)
{
    const unsigned char *addr, *name, *data;
    unsigned dlen, nlen, i;
    int ffe0, match, tpms, vm;
    unsigned short h;
    signed char rssi;
    char buf[352];
    unsigned o;

    if (n < 10) return;
    addr = r + 2;
    dlen = r[8];
    if (9 + dlen + 1 > n) return;
    data = r + 9;
    rssi = (signed char)r[9 + dlen];
    h = hash16(addr, 6);
    ad_scan(data, dlen, &name, &nlen, &ffe0);
    /* a BT10 sensor stays a sensor (an A line) whatever name it carries */
    vm = name && nlen && ci_contains(name, nlen, "vietmap tpms") &&
         !bt10_beacon(data, dlen);
    match = ffe0 || vm || (name && nlen &&
                           (ci_contains(name, nlen, "cx5-") ||
                            ci_contains(name, nlen, "ttc")));
    tpms = !match && tpms_like(data, dlen);
    n_reports++;
    seen_add(h);
    if (!pinned) {
        if (tpms) emit_adv('A', addr, rssi, data, dlen);
        else if (!match && mai_like(data, dlen, addr)) emit_adv('B', addr, rssi, data, dlen);
    }

    if (discovery) {
        discover_ad(r,dlen,rssi, tpms ? 'A' : mai_like(data,dlen,addr) ? 'B' : match ? 'T' : '-');
        return;
    }
    if (pinned) {
        match = pin_match(addr,r[1]);
        if (match && !box_found && r[0]<=1)
            named_thaco = name && (ci_contains(name,nlen,"cx5-") || ci_contains(name,nlen,"ttc"));
    }

    /* remember the first connectable match: that is what D connects to.
     * The address stays in memory and is never written to the log. */
    if (match && !box_found && (r[0] == 0x00 || r[0] == 0x01) && !skipped(addr)) {
        for (i = 0; i < 6; i++) box_addr[i] = addr[i];
        box_addr_type = r[1];
        box_rssi = rssi;
        box_vm = vm;
        box_found = 1;
        have_addr = 1;
    }

    o = put_ts(buf, 0);
    o = put_str(buf, o, sizeof buf, match ? "D MATCH h=" : "D h=");
    o = put_hex16(buf, o, sizeof buf, h);
    o = put_str(buf, o, sizeof buf, " e=");      /* 0 = connectable */
    o = put_u(buf, o, sizeof buf, r[0]);
    o = put_str(buf, o, sizeof buf, " t=");
    o = put_u(buf, o, sizeof buf, r[1]);
    o = put_str(buf, o, sizeof buf, " rssi=-");
    o = put_u(buf, o, sizeof buf, (unsigned long)(rssi < 0 ? -rssi : rssi));
    o = put_str(buf, o, sizeof buf, " adlen=");
    o = put_u(buf, o, sizeof buf, dlen);
    if (ffe0) o = put_str(buf, o, sizeof buf, " ffe0");
    if (tpms) o = put_str(buf, o, sizeof buf, " tpms");
    if (match && !pinned) {
        o = put_str(buf, o, sizeof buf, " oui=");
        for (i = 0; i < 3; i++) {                /* vendor part only */
            if (i) buf[o++] = ':';
            o = put_hex8(buf, o, sizeof buf, addr[5 - i]);
        }
        if (name && nlen) {
            o = put_str(buf, o, sizeof buf, " name=");
            for (i = 0; i < nlen && i < 24 && o < sizeof buf - 2; i++) {
                unsigned char c = name[i];
                buf[o++] = (c >= 32 && c < 127) ? (char)c : '.';
            }
        }
        o = put_str(buf, o, sizeof buf, " ad=");
        for (i = 0; i < dlen && o + 2 < sizeof buf; i++)
            o = put_hex8(buf, o, sizeof buf, data[i]);
    }
    buf[o++] = '\n';
    /* stay mode scans again after every drop, possibly in a car park full
     * of phones: keep the box's lines, cap everybody else's */
    if (stay && !match && d_logged >= D_LOG_MAX) return;
    d_logged++;
    emit(buf, o);
}

/* ------------------------------------------------------------- ATT side */

/* one ATT PDU, wrapped in L2CAP (CID 4) and one ACL packet */
static int att_send(const unsigned char *pdu, unsigned n)
{
    unsigned char b[64];
    unsigned h, i;

    if (our_handle < 0 || n + 9 > sizeof b) return 0;
    h = (unsigned)our_handle | 0x2000;           /* pb = start, bc = 0 */
    b[0] = 0x02;
    b[1] = (unsigned char)(h & 0xff);
    b[2] = (unsigned char)(h >> 8);
    b[3] = (unsigned char)((n + 4) & 0xff);
    b[4] = (unsigned char)((n + 4) >> 8);
    b[5] = (unsigned char)(n & 0xff);
    b[6] = (unsigned char)(n >> 8);
    b[7] = 0x04; b[8] = 0x00;                    /* CID 0x0004 = ATT */
    for (i = 0; i < n; i++) b[9 + i] = pdu[i];
    emit_pkt("Q att", pdu, n);
    att_sent_ms = now_ms();
    return uart_send(b, n + 9);
}

static int att_read_by_type(uint16_t from)
{
    unsigned char p[7];
    p[0] = 0x08;                                 /* Read By Type Request */
    p[1] = (unsigned char)(from & 0xff);
    p[2] = (unsigned char)(from >> 8);
    p[3] = pinned ? (unsigned char)svc_end : 0xff;
    p[4] = pinned ? (unsigned char)(svc_end>>8) : 0xff;
    p[5] = 0x03; p[6] = 0x28;                    /* 0x2803 characteristic */
    return att_send(p, sizeof p);
}

static int att_find_info(uint16_t from, uint16_t to)
{
    unsigned char p[5];
    p[0] = 0x04;                                 /* Find Information Request */
    p[1] = (unsigned char)(from & 0xff);
    p[2] = (unsigned char)(from >> 8);
    p[3] = (unsigned char)(to & 0xff);
    p[4] = (unsigned char)(to >> 8);
    return att_send(p, sizeof p);
}

static int att_write_cccd(void)
{
    unsigned char p[5];
    p[0] = 0x12;                                 /* Write Request */
    p[1] = (unsigned char)(ffe1_cccd & 0xff);
    p[2] = (unsigned char)(ffe1_cccd >> 8);
    p[3] = 0x01; p[4] = 0x00;                    /* notifications on */
    return att_send(p, sizeof p);
}

/* "BLE" without a response: what starts the box's stream (../PROTOCOL.md) */
static int att_write_ble(void)
{
    unsigned char p[6];
    p[0] = 0x52;                                 /* Write Command */
    p[1] = (unsigned char)(ffe1_val & 0xff);
    p[2] = (unsigned char)(ffe1_val >> 8);
    p[3] = 'B'; p[4] = 'L'; p[5] = 'E';
    return att_send(p, sizeof p);
}

static void att_advance(void);
static void not_our_box(const char *why);
static void leave_send(uint64_t now);

static int att_select_icar(void)
{
    if (!icar_val) return 0;
    icar_profile = 1;
    ffe1_val = icar_val;
    ffe1_cccd = 0;
    icar_desc_from = (uint16_t)(icar_val + 1);
    fifo_line("I profile icar\n", 15);
    emit_mark_u("ICAR FFE4 value handle ", ffe1_val);
    att_step = A_DESC;
    att_advance();
    return 1;
}

/* A manually selected address need not advertise FFE0. Verify the
 * primary service and ALL its declarations before choosing a stream.
 * The original first-match ATT path below remains exclusive to auto. */
static uint16_t le_word(const unsigned char *p)
{
    return (uint16_t)(p[0] | (p[1]<<8));
}

static void pin_fail(const char *why)
{
    pin_error=why;
    /* A wrong user-selected profile is recoverable. Keep the controller
     * parked after dropping this handle, until a new explicit request. */
    if (control_path && stay && our_handle >= 0 && !stall_leave) {
        pin_parked=stall_leave=1;
        step=ST_LEAVE;
        st=S_SHADOW;
        stall_leave_ms=now_ms();
        leave_send(stall_leave_ms);
        return;
    }
    inj_abort(why);
}

static void pin_next_stage(void)
{
    unsigned i, matches=0, found=0;
    if (att_step==A_SERVICES) {
        if (!svc_from || svc_from>=svc_end) { pin_fail("service"); return; }
        for (i=0;i<3;i++) {
            streams[i].val=streams[i].end=0;
            streams[i].duplicate=0;
        }
        has_writer=0;
        att_scan_from=(uint16_t)(svc_from+1);
        att_step=A_CHARS;
    } else if (att_step==A_CHARS) {
        for (i=0;i<3;i++) {
            if (!streams[i].val || (i==2 && !has_writer)) continue;
            if (want_profile!='a' && want_profile!="itv"[i]) continue;
            matches+=streams[i].duplicate ? 2 : 1;
            found=i;
        }
        if (matches!=1) { pin_fail(matches ? "ambiguous" : "profile"); return; }
        icar_profile=found==0;
        tw50_profile=found==2;
        ffe1_val=streams[found].val;
        desc_end=streams[found].end ? streams[found].end : svc_end;
        if (desc_end<=ffe1_val) { pin_fail("descriptor"); return; }
        desc_from=(uint16_t)(ffe1_val+1);
        att_step=A_DESC;
    } else if (att_step==A_DESC && ffe1_cccd) {
        att_step=A_CCCD;
    } else { pin_fail("descriptor"); return; }
    att_advance();
}

static void pin_att(const unsigned char *p, unsigned n)
{
    unsigned len,i,j,prev=0,limit;
    int service=att_step==A_SERVICES, desc=att_step==A_DESC;
    if (n==5 && p[0]==1 && p[4]==10 && p[1]==(service ? 0x10 : desc ? 4 : 8)) {
        pin_next_stage(); return;
    }
    if (n<2 || p[0]!=(service ? 0x11 : desc ? 5 : 9)) {
        pin_fail("discovery"); return;
    }
    len=desc ? (p[1]==1 ? 4 : p[1]==2 ? 18 : 0) : p[1];
    if ((!desc && len!=(service ? 6U : 7U) && len!=(service ? 20U : 21U)) ||
        !len || n==2 || (n-2)%len) { pin_fail("discovery"); return; }
    limit=service ? 65535 : desc ? desc_end : svc_end;
    for (i=2;i<n;i+=len) {
        const unsigned char *e=p+i;
        unsigned h=le_word(e);
        if (h<(desc ? desc_from : att_scan_from) || h<=prev || h>limit) {
            pin_fail("range"); return;
        }
        if (service) {
            prev=le_word(e+2);
            if (prev<h) { pin_fail("range"); return; }
            if (uuid16_is(e+4,len-4,0xffe0)) {
                if (svc_from) { pin_fail("ambiguous"); return; }
                svc_from=(uint16_t)h;
                svc_end=(uint16_t)prev;
            }
        } else if (desc) {
            prev=h;
            if (uuid16_is(e+2,len-2,0x2902)) {
                if (ffe1_cccd) { pin_fail("ambiguous"); return; }
                ffe1_cccd=(uint16_t)h;
            }
        } else {
            unsigned v=le_word(e+3);
            int f1=uuid16_is(e+5,len-5,0xffe1);
            if (v!=h+1 || v>limit) { pin_fail("range"); return; }
            prev=v;
            for (j=0;j<3;j++)
                if (streams[j].val && !streams[j].end) streams[j].end=(uint16_t)(h-1);
            if (f1 && (e[2]&0x0c)) has_writer=1;
            if (!(e[2]&0x10)) continue;
            if (uuid16_is(e+5,len-5,0xffe4)) j=0;
            else if (f1 && (e[2]&4)) j=1;
            else if (uuid16_is(e+5,len-5,0xffe2)) j=2;
            else continue;
            if (streams[j].val) streams[j].duplicate=1;
            streams[j].val=(uint16_t)v;
        }
    }
    if (prev==limit) { pin_next_stage(); return; }
    else if (desc) desc_from=(uint16_t)(prev+1);
    else att_scan_from=(uint16_t)(prev+1);
    att_advance();
}

static void att_in(const unsigned char *p, unsigned n)
{
    if (!n) return;
    /* a notification is logged as its frame (emit_frame), once per change
     * in stay mode; the raw copy would be one line per frame for hours */
    if (!pinned && !(stay && p[0] == 0x1B)) emit_pkt("A att", p, n);

    if (p[0] == 0x1B && n >= 4) {                /* Handle Value Notification */
        unsigned h = (unsigned)(p[1] | (p[2] << 8));
        if (h == ffe1_val && (!pinned || (st==S_GAP && att_step==A_PAUSE) ||
                (st==S_RUN && att_step==A_DONE && !stall_leave))) emit_frame(p + 3, n - 3);
        return;
    }
    if (st != S_WAITATT) return;
    if (switching) { st=S_RUN; att_step=A_CHARS; return; }
    if (pinned && att_step!=A_CCCD) { pin_att(p,n); return; }
    if (pinned && (n!=1 || p[0]!=0x13)) { pin_fail("descriptor"); return; }

    if (p[0] == 0x01 && n >= 5) {                /* Error Response */
        if (att_step == A_CHARS && p[4] == 0x0A) {
            /* "attribute not found": the end of the characteristic list */
            if (!ffe1_val) {
                if (box_vm) { not_our_box("no FFE2 characteristic on the TW50"); return; }
                if (att_select_icar()) return;
                not_our_box("no FFE1/FFE4 characteristic on the box"); return;
            }
            att_step = A_DESC;
            att_advance();
            return;
        }
        if (att_step == A_DESC) {                /* no descriptor in range */
            if (icar_profile) { inj_abort("ICAR has no notification CCCD"); return; }
            if (tw50_profile) { inj_abort("TW50 has no notification CCCD"); return; }
            att_step = A_CCCD;                   /* try the usual place */
            ffe1_cccd = (uint16_t)(ffe1_val + 1);
            att_advance();
            return;
        }
        inj_abort("the box refused an ATT request");
        return;
    }

    if (p[0] == 0x09 && att_step == A_CHARS && n >= 2) {
        unsigned len = p[1], i;
        uint16_t last = 0;
        if ((len != 7 && len != 21) || (n - 2) % len) {
            inj_abort("odd characteristic list"); return;
        }
        for (i = 2; i + len <= n; i += len) {
            const unsigned char *e = p + i;
            last = (uint16_t)(e[0] | (e[1] << 8));
            if (icar_val && !icar_desc_end && last > icar_val)
                icar_desc_end = (uint16_t)(last - 1);
            if (box_vm) {                        /* TW50: FFE2 that notifies */
                if (uuid16_is(e + 5, len - 5, 0xffe2) &&
                    (e[2] & 0x10) && !ffe1_val)
                    ffe1_val = (uint16_t)(e[3] | (e[4] << 8));
                continue;
            }
            if (uuid16_is(e + 5, len - 5, 0xffe4) &&
                (e[2] & 0x10) && !icar_val) {
                icar_val = (uint16_t)(e[3] | (e[4] << 8));
            }
            /* THACO's FFE1 notifies (../PROTOCOL.md): one that cannot is
             * not the box's stream, whatever its UUID */
            if (uuid16_is(e + 5, len - 5, 0xffe1) && (e[2] & 0x10))
                ffe1_val = (uint16_t)(e[3] | (e[4] << 8));
        }
        if (ffe1_val && box_vm) {
            tw50_profile = 1;
            fifo_line("I profile tw50\n", 15);
            emit_mark_u("TW50 FFE2 value handle ", ffe1_val);
            att_step = A_DESC;
        } else if (ffe1_val) {
            fifo_line("I profile thaco\n", 16);
            emit_mark_u("FFE1 value handle ", ffe1_val);
            att_step = A_DESC;
        } else if (last && last < 0xFFFF) {
            att_scan_from = (uint16_t)(last + 1);  /* keep looking */
        } else {
            if (box_vm) { not_our_box("no FFE2 characteristic on the TW50"); return; }
            if (att_select_icar()) return;
            not_our_box("no FFE1/FFE4 characteristic on the box");
            return;
        }
        att_advance();
        return;
    }

    if (p[0] == 0x05 && att_step == A_DESC && n >= 2) {
        unsigned fmt = p[1], i, sz = (fmt == 0x01) ? 4 : 18, last = 0;
        if ((fmt != 1 && fmt != 2) || n <= 2 || (n - 2) % sz) {
            inj_abort("odd descriptor list"); return;
        }
        for (i = 2; i + sz <= n; i += sz) {
            const unsigned char *e = p + i;
            last = (unsigned)(e[0] | (e[1] << 8));
            if (uuid16_is(e + 2, sz - 2, 0x2902) &&
                !(tw50_profile && ffe1_cccd) &&
                (!icar_profile || ((unsigned)(e[0] | (e[1] << 8)) > ffe1_val &&
                 (unsigned)(e[0] | (e[1] << 8)) <= (icar_desc_end ? icar_desc_end : 0xffff))))
                ffe1_cccd = (uint16_t)(e[0] | (e[1] << 8));
        }
        if (icar_profile && !ffe1_cccd) {
            if (last >= icar_desc_from && last < (icar_desc_end ? icar_desc_end : 0xffff)) {
                icar_desc_from = (uint16_t)(last + 1);
                att_advance(); return;
            }
            inj_abort("ICAR has no notification CCCD"); return;
        }
        if (!ffe1_cccd && tw50_profile) { inj_abort("TW50 has no notification CCCD"); return; }
        /* THACO keeps its old guess, the usual place: the path the car ran */
        if (!ffe1_cccd) ffe1_cccd = (uint16_t)(ffe1_val + 1);
        emit_mark_u("CCCD handle ", ffe1_cccd);
        att_step = A_CCCD;
        att_advance();
        return;
    }

    if (p[0] == 0x13 && att_step == A_CCCD) {    /* Write Response */
        emit_mark("notifications switched on");
        att_step = A_PAUSE;
        att_pause_until = now_ms() + 500;        /* the app waits too */
        st = S_GAP;
        return;
    }
}

/* send whatever the ATT phase needs next */
static void att_advance(void)
{
    int ok = 0;
    switch (att_step) {
    case A_SERVICES: {
        unsigned char q[7]={0x10,0,0,0xff,0xff,0,0x28};
        q[1]=(unsigned char)att_scan_from;
        q[2]=(unsigned char)(att_scan_from>>8);
        ok=att_send(q,sizeof q);
        break;
    }
    case A_CHARS: ok = att_read_by_type(att_scan_from); break;
    case A_DESC:
        if (pinned) { ok=att_find_info(desc_from,desc_end); break; }
        if (icar_profile && (ffe1_val == 0xffff ||
            (icar_desc_end && icar_desc_end <= ffe1_val))) {
            inj_abort("ICAR has no descriptor range"); return;
        }
        ok = att_find_info(icar_profile ? icar_desc_from : (uint16_t)(ffe1_val + 1),
                           icar_profile ? (icar_desc_end ? icar_desc_end : 0xffff) :
                           (uint16_t)(ffe1_val + 3 > 0xFFFF ? 0xFFFF : ffe1_val + 3));
        break;
    case A_CCCD: ok = att_write_cccd(); break;
    case A_START:
        ok = (icar_profile || tw50_profile || (pinned && !(want_profile=='t' && named_thaco)))
             ? 1 : att_write_ble();
        if (ok) {
            emit_mark(icar_profile ? "ICAR notifications enabled (experimental)" :
                      tw50_profile ? "TW50 notifications enabled (experimental)" :
                      pinned && !(want_profile=='t' && named_thaco) ? "THACO notifications only" :
                      "asked the box to start streaming");
            att_step = A_DONE;
            st = S_RUN;
            run_from = now_ms();
            run_until = run_from + run_ms;
            emit_hb("up");
            return;
        }
        break;
    default:
        return;
    }
    if (!ok) { inj_abort("could not send an ATT request"); return; }
    st = S_WAITATT;
}

/* Discovery found no stream of ours on the device we connected to: a TW50
 * whose name was only in the scan response we do not ask for, or a stranger
 * advertising FFE0 in a car park. 1.0.9 aborted here, and TPMS was gone
 * until bds restarted (REVIEW-1.0.9 P2). In stay mode drop the link the way
 * a silent one is dropped, keep the address out of the next rounds and look
 * again. Nothing has been written to the device. A one-off run still stops. */
static void not_our_box(const char *why)
{
    uint64_t now;
    unsigned k;

    if (!stay || our_handle < 0) { inj_abort(why); return; }
    emit_mark2("not our box: ", why);
    for (k = 0; k < 6; k++) skip_addr[skip_n % SKIP_MAX][k] = box_addr[k];
    skip_n++;
    have_addr = 0;                       /* the next look scans */
    direct_try = 0;
    now = now_ms();
    stall_leave = 1;
    stall_leave_ms = now;
    step = ST_LEAVE;
    st = S_SHADOW;
    leave_send(now);
}

/* ------------------------------------------------- flow-control rewrite */

/* Number_Of_Completed_Packets lists several connections at once. Our link
 * may be in it next to bds's. Swallowing the whole event would rob bds of
 * credits for its own links (its audio would stall); passing ours through
 * would tell it about a connection it does not know. So the event is
 * rewritten with our entry removed. INERT while we hold no connection -
 * then the bytes are passed through untouched, which is what makes the
 * scan-only mode behave exactly as v2 did. */
static int rewrite_ncp(unsigned char *p, unsigned *np)
{
    unsigned n = *np, cnt, i, w = 4, kept = 0;
    unsigned char out[260];

    if (our_handle < 0 || n < 4) return 0;
    cnt = p[3];
    if (3u + 1u + cnt * 4u != n) return 0;        /* malformed: leave alone */
    out[0] = p[0]; out[1] = p[1];
    for (i = 0; i < cnt; i++) {
        const unsigned char *e = p + 4 + i * 4;
        unsigned h = (unsigned)(e[0] | (e[1] << 8)) & 0x0FFF;
        if (h == (unsigned)our_handle) continue;
        out[w++] = e[0]; out[w++] = e[1]; out[w++] = e[2]; out[w++] = e[3];
        kept++;
    }
    if (kept == cnt) return 0;                    /* nothing of ours in it */
    n_ncp_rewrite++;
    if (!kept) { *np = 0; return 1; }             /* all ours: swallow it */
    out[2] = (unsigned char)(1 + kept * 4);
    out[3] = (unsigned char)kept;
    for (i = 0; i < w; i++) p[i] = out[i];
    *np = w;
    return 1;
}

/* ------------------------------------------------- our connection's ACL */

static unsigned char l2_buf[L2_MAX];
static unsigned l2_len, l2_want;

static void acl_in(const unsigned char *p, unsigned n)
{
    unsigned pb = (unsigned)(p[2] >> 4) & 0x3;
    unsigned dlen = (unsigned)(p[3] | (p[4] << 8));
    const unsigned char *d = p + 5;
    unsigned i;

    if (n < 5 + dlen) return;
    if (pb == 0x2) { l2_len = 0; l2_want = 0; }   /* first fragment */
    for (i = 0; i < dlen; i++) {
        if (l2_len >= L2_MAX) { l2_len = 0; l2_want = 0; return; }
        l2_buf[l2_len++] = d[i];
    }
    if (l2_len >= 4 && !l2_want)
        l2_want = 4u + (unsigned)(l2_buf[0] | (l2_buf[1] << 8));
    if (l2_want && l2_len >= l2_want) {
        unsigned cid = (unsigned)(l2_buf[2] | (l2_buf[3] << 8));
        if (cid == 0x0004) att_in(l2_buf + 4, l2_want - 4);
        l2_len = 0; l2_want = 0;
    }
}

/* ---------------------------------------------- the command sequence */

static int send_cmd(const unsigned char *c, unsigned n, uint16_t op, int status)
{
    le_claim = 1;
    /* LE Create Connection carries the box's address (bytes 10-15, low byte
     * first). Like the D lines, the log keeps only the vendor part. */
    if (op == OP_LE_CREATE_CONN) emit_pkt_hiding("Q", c, n, 10, 13);
    else                         emit_pkt("Q", c, n);
    if (!uart_send(c, n)) {
        inj_abort("our command could not be written in time");
        return 0;
    }
    /* proof the write came back. Trip 7's log ended on a Q line with nothing
     * after it, and this is the line that says whether the write was where
     * it stopped. */
    emit_mark("command written");
    inj_op = op;
    inj_expect_status = status;
    inj_sent_ms = now_ms();
    st = S_WAITCC;
    return 1;
}

static int send_connect(void)
{
    unsigned char c[29];
    unsigned i;
    if (discovery || (pinned && !pin_match(box_addr,box_addr_type))) {
        inj_abort("selected receiver mismatch"); return 0;
    }
    c[0] = 0x01; c[1] = 0x0d; c[2] = 0x20; c[3] = 0x19;
    c[4] = 0x60; c[5] = 0x00;            /* scan interval 60 ms */
    c[6] = 0x30; c[7] = 0x00;            /* scan window    30 ms */
    c[8] = 0x00;                         /* use the address below */
    c[9] = box_addr_type;
    for (i = 0; i < 6; i++) c[10 + i] = box_addr[i];
    c[16] = 0x00;                        /* our address type: public */
    c[17] = 0x50; c[18] = 0x00;          /* conn interval min 100 ms */
    c[19] = 0x60; c[20] = 0x00;          /* max 120 ms: gentle on the */
    c[21] = 0x00; c[22] = 0x00;          /* phone's classic link      */
    /* 20 s, not 5: the box sits at -80 to -100 dBm and shares the chip's
     * air time with the phone, and every 5 s gap was a drop and a minute
     * of searching. A box that is really gone is still caught by stall_ms. */
    c[23] = 0xd0; c[24] = 0x07;          /* supervision timeout 20 s */
    c[25] = 0x00; c[26] = 0x00;
    c[27] = 0x00; c[28] = 0x00;
    emit_mark("connecting to the box");
    return send_cmd(c, sizeof c, OP_LE_CREATE_CONN, 1);
}

static int send_disconnect(void)
{
    unsigned char c[7];
    c[0] = 0x01; c[1] = 0x06; c[2] = 0x04; c[3] = 0x03;
    c[4] = (unsigned char)(our_handle & 0xff);
    c[5] = (unsigned char)((our_handle >> 8) & 0x0f);
    c[6] = 0x13;
    emit_mark("disconnecting");
    return send_cmd(c, sizeof c, OP_DISCONNECT, 1);
}

/* Where the sequence starts: always with the chip's own list of the commands
 * it supports. Trip 8 is why. It put the write first, got "unsupported
 * feature or parameter value" back, and left us unable to say whether the
 * chip claims that command at all - the one read that would answer it had
 * been pushed to the back of the queue after trip 7 wedged on it, and the
 * fault behind that wedge is fixed. The list costs one harmless read that
 * bds itself makes at start-up. */
static int first_step(void)
{
    /* TPMS_V3_LEFIRST: go straight at Write LE Host Support. Trip 8 showed
     * that one command, one reply and a stand-down works perfectly on the
     * car; it is everything AFTER the first exchange that stops happening.
     * So the question worth a trip gets asked first, on its own, and does not
     * depend on a continuation that is still unexplained. */
    if (le_first && le_host_knob) return ST_HS_WRITE;
    return ST_CMDS_READ;
}

static int inj_send_step(uint64_t now)
{
    unsigned char c[16];
    unsigned n = 0;
    uint16_t op = 0;

    (void)now;
    switch (step) {
    case ST_HS_READ:
    case ST_HS_CHECK:
        op = OP_EXT_FEATURES;
        c[0] = 0x01; c[1] = 0x04; c[2] = 0x10; c[3] = 0x01;
        c[4] = 0x01;                     /* page 1: the host feature bits */
        n = 5;
        break;
    case ST_CMDS_READ:
        op = OP_LOCAL_CMDS;
        c[0] = 0x01; c[1] = 0x02; c[2] = 0x10; c[3] = 0x00; n = 4;
        break;
    case ST_VSLE:
        op = OP_VS_LE_ENABLE;
        c[0] = 0x01; c[1] = 0x5b; c[2] = 0xfd; c[3] = 0x02;
        c[4] = 0x01; c[5] = 0x01;        /* exactly what TI's add-on sends */
        n = 6;
        emit_mark("asking the chip for TI's LE Enable (0xFD5B 01 01)");
        break;
    case ST_HS_WRITE:
        op = OP_WRITE_LE_HOST;
        c[0] = 0x01; c[1] = 0x6d; c[2] = 0x0c; c[3] = 0x02;
        c[4] = 0x01;                     /* LE Supported (Host) = yes */
        c[5] = (unsigned char)(le_simul ? 1 : 0);
        n = 6;
        emit_mark("switching the chip's LE host support on");
        break;
    case ST_LE_MASK:
        op = OP_LE_EVENT_MASK;
        c[0] = 0x01; c[1] = 0x01; c[2] = 0x20; c[3] = 0x08;
        c[4] = 0x1f; c[5] = c[6] = c[7] = c[8] = c[9] = c[10] = c[11] = 0x00;
        n = 12;
        break;
    case ST_LE_BUF:
        op = OP_LE_BUF_SIZE;
        c[0] = 0x01; c[1] = 0x02; c[2] = 0x20; c[3] = 0x00; n = 4;
        break;
    case ST_LE_FEAT:
        op = OP_LE_FEATURES;
        c[0] = 0x01; c[1] = 0x03; c[2] = 0x20; c[3] = 0x00; n = 4;
        break;
    case ST_LE_STATES:
        op = OP_LE_STATES;
        c[0] = 0x01; c[1] = 0x1c; c[2] = 0x20; c[3] = 0x00; n = 4;
        break;
    case ST_SCAN_OFF0:
        op = OP_LE_SCAN_ENABLE;
        c[0] = 0x01; c[1] = 0x0c; c[2] = 0x20; c[3] = 0x02;
        c[4] = 0x00; c[5] = 0x00; n = 6;
        break;
    case ST_SCAN_PARAMS:
        op = OP_LE_SCAN_PARAMS;
        c[0] = 0x01; c[1] = 0x0b; c[2] = 0x20; c[3] = 0x07;
        c[4] = active_scan ? 0x01 : 0x00; /* same bounded low-duty windows */
        c[5] = 0x00; c[6] = 0x02;        /* interval 320 ms */
        c[7] = 0x18; c[8] = 0x00;        /* window    15 ms */
        c[9] = 0x00; c[10] = 0x00;
        n = 11;
        break;
    case ST_SCAN_ON:
        op = OP_LE_SCAN_ENABLE;
        c[0] = 0x01; c[1] = 0x0c; c[2] = 0x20; c[3] = 0x02;
        c[4] = 0x01; c[5] = 0x01;        /* on, duplicates filtered */
        n = 6;
        break;
    case ST_SCAN_OFF:
        op = OP_LE_SCAN_ENABLE;
        c[0] = 0x01; c[1] = 0x0c; c[2] = 0x20; c[3] = 0x02;
        c[4] = 0x00; c[5] = 0x00;        /* off */
        n = 6;
        break;
    case ST_CONNECT:
        return send_connect();
    case ST_LEAVE:
        return send_disconnect();
    default:
        return 0;
    }
    if (step == ST_SCAN_ON) scan_on = 1;
    return send_cmd(c, n, op, 0);
}

/* what to do once a step's reply has arrived cleanly. p/n are the reply
 * itself, because the first steps are questions whose answers we read. */
static void step_done(const unsigned char *p, unsigned n)
{
    switch (step) {
    case ST_HS_READ:
    case ST_HS_CHECK:
        /* CC for 0x1004: 04 0E len ncmd op op status page max_page f0..f7 */
        if (n >= 17) {
            le_host_bit = (p[9] & 0x02) ? 1 : 0;
            emit_pkt("# page 1 of the chip's features:", p + 7, 10);
        } else {
            le_host_bit = -1;
            emit_mark("page 1 came back too short to read");
        }
        emit_mark_u("LE host support bit: ",
                    (unsigned long)(le_host_bit < 0 ? 9 : le_host_bit));
        if (step == ST_HS_CHECK) {
            if (le_host_bit == 0) {
                inj_abort("the chip would not switch LE host support on");
                return;
            }
            if (le_host_bit == 1) emit_mark("LE host support is on now");
            else emit_mark("cannot confirm the bit; asking the LE queries anyway");
            step = ST_LE_MASK;
            st = S_SHADOW;
            return;
        }
        if (le_host_bit == 1) {
            emit_mark("the chip already has LE host support on");
            step = ST_LE_MASK;
        } else if (!le_host_knob) {
            emit_mark("leaving LE host support alone (TPMS_V3_LEHOST=0): the "
                      "LE queries below are expected to be refused");
            step = ST_LE_MASK;
        } else {
            step = ST_HS_WRITE;
        }
        st = S_SHADOW;
        return;
    case ST_CMDS_READ:
        /* Octets 24-31 of Supported Commands are where the LE commands
         * live, Read/Write LE Host Support among them. All zero means the
         * firmware has no LE at all and no bit we set will help. */
        if (n >= 7 + 32) emit_pkt("# chip LE command bits 24-31:", p + 7 + 24, 8);
        else emit_mark("the command list came back too short to read");
        step = vsle ? ST_VSLE : ST_HS_READ;
        st = S_SHADOW;
        return;
    case ST_VSLE:
        vsle_ok = 1;
        emit_mark("*** the chip ACCEPTED TI's LE Enable - the command is "
                  "real on this ROM ***");
        step = ST_HS_READ;               /* now re-read page 1 and go on */
        st = S_SHADOW;
        return;
    case ST_HS_WRITE:
        le_host_written = 1;
        if (bts_served)
            emit_mark("Write LE Host Support ACCEPTED with the spliced "
                      "service pack - the BLE add-on took");
        if (one_shot) {
            st = S_DONE;
            emit_mark(bts_served
                ? "TPMS V3 RESULT: LE HOST SUPPORT ACCEPTED with the BLE pack "
                  "(one exchange, stopped)"
                : "TPMS V3 RESULT: LE HOST SUPPORT ACCEPTED, stock pack "
                  "(one exchange, stopped)");
            return;
        }
        break;                           /* next: read page 1 back */
    case ST_LE_STATES:
        emit_mark("phase B done: the chip answered every LE query");
        if (stop_after == 0) {
            st = S_DONE;
            emit_mark("TPMS V3 RESULT: LE REACHABLE (stopped after the queries)");
            return;
        }
        break;
    case ST_SCAN_ON:
        scan_until = now_ms() + scan_ms;
        emit_mark_u("scan window open, round ", (unsigned long)(inj_round + 1));
        emit_hb("scan");
        step = ST_SCAN_OFF;
        st = S_GAP;
        return;
    case ST_SCAN_OFF:
        scan_on = 0;
        inj_round++;
        emit_mark_u("scan round done, sightings so far ", n_reports);
        if (box_found && stop_after >= 2) {
            step = ST_CONNECT;
            st = S_SHADOW;
            emit_hb("connect");
            return;
        }
        if (box_found && stop_after == 1 && !stay) {
            st = S_DONE;
            emit_mark("TPMS V3 RESULT: THE BOX WAS SEEN (stopped before connecting)");
            return;
        }
        if (rounds_max && inj_round >= rounds_max) {
            st = S_DONE;
            if (box_found)
                emit_mark("TPMS V3 RESULT: THE BOX WAS SEEN (stopped before connecting)");
            else
                emit_mark("TPMS V3 RESULT: scanning finished, the box was not seen");
            return;
        }
        round_at = now_ms() + (fast_rounds ? relink_ms : gap_ms);
        if (fast_rounds) fast_rounds--;
        step = ST_SCAN_PARAMS;
        st = S_GAP;
        return;
    case ST_CONNECT:
        /* command status only says "accepted"; the link is not up until
         * LE_Connection_Complete arrives */
        st = S_WAITCONN;
        inj_sent_ms = now_ms();
        return;
    case ST_LEAVE:
        if (stall_leave) {
            /* our own drop of a silent link: the box is looked for again
             * once the controller confirms it (Disconnection Complete) */
            st = S_RUN;
            return;
        }
        st = S_DONE;
        if (n_frames)
            emit_mark("TPMS V3 RESULT: TYRE DATA READ FROM THE BOX");
        else
            emit_mark("TPMS V3 RESULT: connected and set up, but no frames came");
        return;
    default:
        break;
    }
    step++;
    st = S_SHADOW;
}

static void inj_reply(const unsigned char *p, unsigned n)
{
    unsigned char status;
    int is_status = (p[1] == 0x0F);

    emit_pkt("A", p, n);
    if (st != S_WAITCC) return;
    /* a late reply to an earlier command of ours (a Disconnect we stopped
     * waiting for) is not the answer to the one we are waiting on now */
    {
        uint16_t op = is_status ? (n >= 7 ? (uint16_t)(p[5] | (p[6] << 8)) : 0)
                                : (n >= 6 ? (uint16_t)(p[4] | (p[5] << 8)) : 0);
        if (op != inj_op) return;
    }

    status = is_status ? p[3] : (n >= 7 ? p[6] : 0xff);
    if (is_status != inj_expect_status) {
        inj_abort("the chip answered in an unexpected form");
        return;
    }
    /* Trip 14 (10 Oct 2026): the WL1283 answers LE Set Scan Enable "off"
     * with 0x0C, Command Disallowed, when nothing is scanning - the safety
     * "off" before our first scan met exactly that and we aborted with the
     * scan never started. Off is what we wanted, and off is what it is. */
    if (status == 0x0C && inj_op == OP_LE_SCAN_ENABLE &&
        (step == ST_SCAN_OFF0 || step == ST_SCAN_OFF)) {
        emit_mark("0x0C to scan off: the chip was not scanning (its way of "
                  "saying so) - going on");
        step_done(p, n);
        return;
    }
    if (status != 0x00 && step == ST_SCAN_PARAMS && active_scan &&
        (status == 0x12 || status == 0x11)) {
        active_refused = 1;
        active_scan = 0;
        emit_mark("active scan parameters refused - retrying passive scan");
        st = S_SHADOW;
        return;
    }
    if (status != 0x00) {
        emit_mark_u("reply status not zero: ", status);
        if (step == ST_SCAN_ON) scan_on = 0;
        /* in words, because these three are the whole story of trips 6-8 */
        if (status == 0x01)
            emit_mark("0x01 means the chip does not know that command at all");
        else if (status == 0x0C)
            emit_mark("0x0C means that command is disallowed in the state the "
                      "chip is in");
        else if (status == 0x11)
            emit_mark("0x11 means the chip does not support that command, or "
                      "not that value of the parameter");
        if (status == 0x0C && inj_op >= 0x2000 && inj_op <= 0x20FF) {
            if (le_host_bit == 1)
                emit_mark("0x0C on an LE command with LE host support ON: "
                          "not the host bit - this command, in this state");
            else
                emit_mark("0x0C on an LE command means the chip has LE "
                          "switched off for the host - see TPMS_V3_LEHOST");
        }
        /* TI's script sends this during init, before the stack is up. We
         * send it afterwards, so WHICH refusal we get decides what it is
         * worth. Only 0x01 means the ROM does not have the command. */
        if (inj_op == OP_VS_LE_ENABLE) {
            if (status == 0x01)
                emit_mark("LE Enable: 0x01 UNKNOWN COMMAND. This ROM does "
                          "not have the command TI's add-on opens with, so "
                          "splicing the add-on in will not help. STOP HERE.");
            else if (status == 0x0C)
                emit_mark("LE Enable: 0x0C disallowed NOW. The command "
                          "exists; we asked after the stack was up, and the "
                          "add-on asks during init. Inconclusive - the "
                          "service-pack trip is still worth running.");
            else
                emit_mark("LE Enable: refused, but not as unknown. The "
                          "command exists in some form. Inconclusive - the "
                          "service-pack trip is still worth running.");
        }
        if (status == 0x11 && inj_op == OP_WRITE_LE_HOST) {
            emit_mark("0x11 on Write LE Host Support: this chip will not be "
                      "talked into LE - see the command bits logged above");
            /* The whole point of the splice is this one status byte, so say
             * plainly which question the trip just answered. */
            if (bts_served)
                emit_mark("...and it was refused WITH the spliced service "
                          "pack loaded: the BLE add-on did not take");
            else
                emit_mark("...but bds never read our spliced pack this boot "
                          "- check patchFile= and TPMS_V3_BTS, this trip "
                          "did NOT test the BLE add-on");
        }
        inj_abort("the chip refused our command");
        return;
    }
    step_done(p, n);
}

/* LE_Connection_Complete: the link is up (or it failed) */
static void conn_complete(const unsigned char *p, unsigned n)
{
    if (n < 7) return;
    if (p[4] != 0x00) {
        emit_mark_u("connection failed, status ", p[4]);
        /* the controller has given up on it by itself (or took our cancel),
         * so there is nothing of ours to cancel: in stay mode look again,
         * by scanning if the address from before did not answer */
        conn_cancel_sent = conn_cancel_due = 0;
        if (stay) {
            if (direct_try) direct_failed = 1;
            relink();
            return;
        }
        inj_abort("the box did not accept a connection");
        return;
    }
    our_handle = (int)((unsigned)(p[5] | (p[6] << 8)) & 0x0FFF);
    if (pinned) {
        if (n<15 || !pin_match(p+9,p[8])) { inj_abort("unexpected LE peer"); return; }
        link_epoch++;
        att_step=A_SERVICES;
        last_frame_ms=0;
    }
    conn_made = 1;
    conn_cancel_sent = conn_cancel_due = 0;
    direct_try = direct_failed = 0;
    emit_mark_u("connected, handle ", (unsigned long)our_handle);
    if (switching) { st=S_RUN; att_step=A_CHARS; return; }
    emit_hb("up");
    if (stop_after == 2) {
        step = ST_LEAVE;                 /* straight back out again */
        st = S_SHADOW;
        return;
    }
    att_step = pinned ? A_SERVICES : A_CHARS;
    svc_from=svc_end=0;
    att_scan_from = 0x0001;
    ffe1_val = ffe1_cccd = icar_val = icar_desc_end = icar_desc_from = 0;
    icar_profile = tw50_profile = 0;
    att_advance();
}

/* ------------------------------------------------------------- arming */

static int inj_armed(uint64_t now)
{
    if (filt_fail || tx_lost || !active || the_uart < 0) return 0;
    /* the BLE firmware's RAM has been handed to wideband speech */
    if (wbs_seen) return 0;
    if (!uart_open_ms || now - uart_open_ms < arm_ms) return 0;
    if (!last_bds_io || now - last_bds_io < quiet_ms) return 0;
    if (bds_outstanding != 0) return 0;
    /* Never two commands of ours back to back. Trip 7 was the first trip
     * that ever sent a second one - it went out in the same millisecond as
     * the first one's reply was parsed - and that is where it stopped. One
     * command per pass through bds's own loop is how trips 4-6 behaved. */
    if (last_own_tx && now - last_own_tx < OWN_GAP_MS) return 0;
    if (tx_busy) return 0;                   /* bds is writing right now */
    if (out_len() != 0) return 0;
    if (rx_len != 0) return 0;
    if (n_evt + n_acl + n_sco < MIN_PACKETS) return 0;
    if (!rx_invariant()) return 0;
    return 1;
}

/* May a command of ours that cannot wait for full arming (the connect
 * cancel, the drop of a link of ours) go now? Only the parts of arming about
 * the wire itself: the controller's command slot (a command of bds's still
 * unanswered holds it), our own spacing, and no packet half way through in
 * either direction. */
static int room_on_wire(uint64_t now)
{
    if (filt_fail || tx_lost || the_uart < 0) return 0;
    if (bds_outstanding != 0) return 0;
    if (last_own_tx && now - last_own_tx < OWN_GAP_MS) return 0;
    if (out_len() != 0 || rx_len != 0 || tx_len != 0 || tx_busy) return 0;
    return 1;
}

/* A link of ours is dropped without waiting for full arming, but not over a
 * command of bds's: the Disconnect waits for room on the wire like the
 * connect cancel does, and gives up the same way if the room never comes. */
static void leave_send(uint64_t now)
{
    if (room_on_wire(now)) {
        leave_due = 0;
        /* the wait for the link to close starts when the drop goes out, not
         * when the silence was noticed: review of 24 Oct 2026, 10 s waiting
         * for room left 2 s for the close, and the run aborted */
        if (inj_send_step(now) && stall_leave) stall_leave_ms = now;
        return;
    }
    if (!leave_due) {
        leave_due = 1;
        leave_due_ms = now;
        emit_mark("the drop waits for bds's command to be answered");
        return;
    }
    if (now - leave_due_ms > CONN_TIMEOUT)
        inj_abort("the controller never had room for our disconnect");
}

/* Proof of life for the car-side watchdog (tpms-v3.sh). The wrapper's
 * start counter catches a bds that CRASHES - it is restarted, so the
 * count moves. A bds that HANGS never exits and nothing moves, which is
 * how trip 5 cost five minutes of dead Bluetooth. This line is written
 * every 10 s for as long as we have anything left to do, and it can only
 * be written from inside a hook, so if our code ever wedges bds the log
 * stops growing and the watchdog takes the preload away. While we are
 * still working, clamp_wait holds every wait bds makes to 60 s or less,
 * so the gap between two of these lines is bounded even on a silent
 * radio - that is what makes the watchdog's threshold safe. */
/* One write, no retry loop, no emit(), no `active` check: this has to work
 * when everything else has stopped. Fixed width so rewriting at offset 0
 * never leaves part of an older, longer line behind. */
static void pulse_tick(uint64_t now, int armed)
{
    char buf[PULSE_LEN + 1];
    unsigned o = 0, i;

    if (pulse_fd < 0 || !real_write) return;
    if (pulse_at && now - pulse_at < PULSE_MS) return;
    pulse_at = now;
    pulse_n++;

    o = put_str(buf, o, sizeof buf, "ticks ");
    o = put_u(buf, o, sizeof buf, pulse_n);
    o = put_str(buf, o, sizeof buf, " ms ");
    o = put_u(buf, o, sizeof buf, (unsigned long)now);
    o = put_str(buf, o, sizeof buf, " state ");
    o = put_u(buf, o, sizeof buf, (unsigned long)st);
    o = put_str(buf, o, sizeof buf, " step ");
    o = put_u(buf, o, sizeof buf, (unsigned long)step);
    o = put_str(buf, o, sizeof buf, " active ");
    o = put_u(buf, o, sizeof buf, (unsigned long)(active ? 1 : 0));
    o = put_str(buf, o, sizeof buf, " armed ");
    o = put_u(buf, o, sizeof buf, (unsigned long)(armed ? 1 : 0));
    /* the service pack census again, written where a mute log cannot lose it */
    o = put_str(buf, o, sizeof buf, " pack ok ");
    o = put_u(buf, o, sizeof buf, ff05_ok);
    o = put_str(buf, o, sizeof buf, " bad ");
    o = put_u(buf, o, sizeof buf, ff05_bad);
    for (i = o; i < PULSE_LEN - 1; i++) buf[i] = ' ';
    buf[PULSE_LEN - 1] = '\n';
    lseek(pulse_fd, 0, SEEK_SET);
    real_write(pulse_fd, buf, PULSE_LEN);
}

/* Report the service pack's write census once, as soon as it has settled.
 * bds downloads the whole pack during init, in one burst, so FF05_SETTLE of
 * quiet means the download is over and the number is final. Driven from
 * inj_tick rather than the 10 s alive tick: a mode that stops early - and
 * on-btsask is exactly that - would otherwise finish before the census was
 * ever written, which is the half of the answer the trip went for.
 * Said once, and never if bds sent no writes at all. */
static void ff05_report(const char *partial)
{
    ff05_said = 1;
    if (partial)
        emit_mark2("service pack count is PARTIAL, counting stopped: ", partial);
    emit_mark_u("service pack writes the chip ACCEPTED: ", ff05_ok);
    emit_mark_u("service pack writes refused: ", ff05_bad);
    if (ff05_bad) {
        emit_mark_u("first refusal was write number ", ff05_bad_at);
        emit_mark_u("  with status ", (unsigned long)ff05_bad_st);
    }
    /* Mazda's own pack is 121 of these and the spliced one 188, so the count
     * alone says which file the radio was actually given. */
    if (ff05_seen >= 180)
        emit_mark("that is the spliced pack's count - the BLE block was downloaded");
    else if (ff05_seen >= 118 && ff05_seen <= 124)
        emit_mark("that is Mazda's own pack's count - no BLE block was sent");
}

static void ff05_census(uint64_t now)
{
    if (ff05_said || !ff05_seen) return;
    if (ff05_last_ms && now - ff05_last_ms < FF05_SETTLE) return;
    ff05_report(0);
}

/* Counting is about to stop for good - the filter has given up, and from
 * here every byte passes straight through without being looked at. Say what
 * we have now, or the one number this trip went for is never written. */
static void ff05_final(const char *why)
{
    if (ff05_said || !ff05_seen) return;
    ff05_report(why);
}

static void alive_tick(uint64_t now)
{
    static uint64_t last;

    if (last && now - last < ALIVE_MS) return;
    last = now;
    emit_mark_u("alive, state ", (unsigned long)st);
}

/* <16 lowercase hex> <a|s|m|pin> LF. Prefix d for a temporary scan,
 * followed by the exact mode to restore. No arbitrary HCI or ATT input.
 * One bounded read of an atomically replaced RAM file, never flash. */
static int mode_valid(const char *p, unsigned n)
{
    unsigned i;
    if (n==1) return *p=='a' || *p=='s' || *p=='m';
    if (n!=14 || (*p!='0' && *p!='1') ||
        (p[1]!='a' && p[1]!='i' && p[1]!='t' && p[1]!='v')) return 0;
    for (i=2;i<n;i++)
        if (!(p[i]>='0' && p[i]<='9') && !(p[i]>='a' && p[i]<='f')) return 0;
    return *p=='0' || p[2]>='c';
}

static void control_read(uint64_t now)
{
    char line[36];
    unsigned i, off;
    int fd;
    ssize_t n;
    if (now<control_at) return;
    control_at=now+CONTROL_MS;
    fd=real_open(control_path,O_RDONLY|O_NONBLOCK|O_CLOEXEC|O_NOFOLLOW,0);
    if (fd<0) return;
    n=real_read(fd,line,sizeof line);
    real_close(fd);
    if (n<19 || n>33 || line[n-1]!='\n' || line[16]!=' ') return;
    line[16]=line[n-1]=0;
    for (i=0;i<16;i++)
        if (!(line[i]>='0' && line[i]<='9') && !(line[i]>='a' && line[i]<='f')) return;
    if (path_eq(line,live_id)) return;
    off=line[17]=='d' ? 18 : 17;
    if (!mode_valid(line+off,(unsigned)n-off-1)) return;
    put_str(request_id,0,sizeof request_id,line);
    request_id[16]=0;
    i=put_str(request_mode,0,sizeof request_mode,line+17);
    request_mode[i]=0;
    switching=1;
}

static void control_tick(uint64_t now)
{
    unsigned i;
    int back;
    if (!control_path || wbs_seen || tx_lost || !stay || step<ST_SCAN_PARAMS) return;
    control_read(now);
    back=!switching && scan_expires && now>=scan_expires;
    if (!switching && !back) return;
    /* Never replace a target under an outstanding operation. A connection
     * racing Cancel is still ours until Disconnection Complete. */
    if (st==S_WAITCONN) return;
    if (st==S_WAITCC || st==S_WAITATT || stall_leave || leave_due) return;
    if (our_handle>=0) {
        stall_leave=1; stall_leave_ms=now;
        step=ST_LEAVE; st=S_SHADOW;
        return;
    }
    if (scan_on) {
        if (st==S_GAP && step==ST_SCAN_OFF && room_on_wire(now)) scan_until=now;
        return;
    }
    if (st!=S_GAP && st!=S_SHADOW && !(st==S_RUN && pin_parked)) return;
    if (!back) {
        for (i=0;i<17;i++) live_id[i]=request_id[i];
        i=put_str(resume_mode,0,sizeof resume_mode,request_mode+(request_mode[0]=='d'));
        resume_mode[i]=0;
    }
    restored=back;
    discovery=!back && request_mode[0]=='d';
    scan_expires=discovery ? now+DISCOVERY_MS : 0;
    pinned=!discovery && (resume_mode[0]=='0' || resume_mode[0]=='1') && pin_parse(resume_mode);
    stop_after=discovery || resume_mode[0]=='m' || resume_mode[0]=='s' ? 1 : 3;
    active_scan=!active_refused && (stop_after==1 || default_active);
    switching=pin_parked=0;
    pin_error=NULL;
    have_addr=box_found=direct_try=direct_failed=box_vm=named_thaco=0;
    skip_n=0; box_rssi=0;
    ffe1_val=ffe1_cccd=icar_val=icar_desc_end=icar_desc_from=0;
    icar_profile=tw50_profile=0; att_step=A_CHARS;
    last_frame_ms=0; l2_len=l2_want=0;
    inj_round=0; fast_rounds=FAST_ROUNDS;
    round_at=now; st=S_GAP; step=ST_SCAN_PARAMS;
    emit_mark(discovery ? "temporary BLE discovery" : "BLE source applied");
    emit_hb("scan");
}

static void inj_tick(void)
{
    uint64_t now;

    /* our own part of the run can end before the download has settled; the
     * census is bds's, not ours, so it still has to be said */
    if (st == S_DONE || st == S_FAIL) {
        /* still proof of life: trip 13 stopped by design at 88 s and could
         * not show whether bds went on reading the radio - it had not, and
         * nothing in the log said so. These lines are only written while
         * bds keeps calling into us, so they keep coming exactly as long
         * as its reader is alive. */
        now = now_ms();
        if (!ff05_said && ff05_seen) ff05_census(now);
        alive_tick(now);
        pulse_tick(now, 0);
        /* A late reader still needs the terminal reason and the ability
         * to change the next boot. No command or radio retry here. */
        if (stay && (pinned || discovery || control_path) && now-last_hb_ms>=HB_MS)
            emit_hb("absent");
        return;
    }
    if (filt_fail) { ff05_final("parser gave up"); inj_abort("parser gave up"); return; }
    now = now_ms();
    alive_tick(now);
    ff05_census(now);
    pulse_tick(now, inj_armed(now));
    control_tick(now);

    if (st == S_WAITCC) {
        if (now - inj_sent_ms > CC_TIMEOUT) {
            /* Trip of 20 Oct 2026: the drop of a silent link got no reply,
             * the run aborted and TPMS was gone until bds restarted. The
             * link may well be closing; give the chip the same time as any
             * drop of ours to say so, then look again. */
            if (stay && stall_leave && step == ST_LEAVE) {
                emit_mark("no reply to our disconnect - waiting for the link "
                          "to close");
                stall_leave_ms = now;
                st = S_RUN;
                return;
            }
            inj_abort("no reply to our command");
        }
        return;
    }
    if (st == S_WAITCONN) {
        if (stay && conn_cancel_sent) {
            if (now - conn_cancel_ms > CC_TIMEOUT)
                inj_abort("the chip never answered our connect cancel");
            return;
        }
        if (switching || now - inj_sent_ms > CONN_TIMEOUT) {
            /* stay mode: the box is out of reach for now, not gone for the
             * whole drive - cancel, and Connection Complete (status 0x02)
             * brings us back to looking. The cancel is a command like any
             * other: it waits until the controller has room for it. */
            if (stay) {
                static const unsigned char cancel[] = { 0x01, 0x0E, 0x20, 0x00 };
                if (!conn_cancel_due) {
                    conn_cancel_due = 1;
                    conn_cancel_due_ms = now;
                    emit_mark("the box did not answer the connect - cancelling it");
                }
                if (room_on_wire(now)) {
                    if (uart_send(cancel, sizeof cancel)) {
                        conn_cancel_due = 0;
                        conn_cancel_sent = 1;
                        conn_cancel_ms = now;
                        emit_mark("connect cancel sent");
                    } else {
                        inj_abort("the connect cancel could not be sent");
                    }
                    return;
                }
                if (now - conn_cancel_due_ms > CONN_TIMEOUT)
                    inj_abort("the controller never had room for our connect cancel");
                return;
            }
            inj_abort("the box never connected");
        }
        return;
    }
    if (st == S_WAITATT) {
        if (now - att_sent_ms > ATT_TIMEOUT) inj_abort("the box did not answer ATT");
        return;
    }
    if (st == S_RUN) {
        if (pin_parked && our_handle<0) {
            if (now-last_hb_ms>=HB_MS) emit_hb("absent");
            return;
        }
        if (now - last_hb_ms >= HB_MS) emit_hb((n_frames || pinned) ? "up" : "connect");
        if (stay && stall_leave) {
            /* the link closed while we were not looking for it */
            if (our_handle < 0) { relink(); return; }
            if (now - stall_leave_ms > CONN_TIMEOUT)
                inj_abort("the chip never confirmed our disconnect");
            return;
        }
        if (stay && our_handle >= 0 &&
            now - (last_frame_ms > run_from ? last_frame_ms : run_from) >
            (tw50_profile && stall_ms < TW50_STALL_MS ? TW50_STALL_MS : stall_ms)) {
            /* the app does the same on a silent link: start again */
            emit_mark("no frame from the box for a while - dropping the link "
                      "to start again");
            stall_leave = 1;
            stall_leave_ms = now;
            step = ST_LEAVE;
            st = S_SHADOW;
            leave_send(now);
            return;
        }
        if (run_ms && now >= run_until) {   /* run_ms 0 = stay up for good */
            emit_mark_u("run finished, frames read ", n_frames);
            step = ST_LEAVE;
            st = S_SHADOW;
            if (our_handle >= 0) leave_send(now);
            else if (inj_armed(now)) inj_send_step(now);
        }
        return;
    }
    if (st == S_GAP) {
        if (att_step == A_PAUSE) {               /* the 500 ms before "BLE" */
            if (now < att_pause_until) return;
            att_step = A_START;
            att_advance();
            return;
        }
        /* stay mode with no box: sensors may be all there is, and the daemon
         * writes data.json only when a line comes */
        if (stay && now - last_hb_ms >= HB_MS) emit_hb("scan");
        if (scan_on) {
            if (now < scan_until && !(box_found && stop_after >= 2)) return;
            if ((switching || (scan_expires && now>=scan_expires)) && !room_on_wire(now)) {
                scan_until=now+CANCEL_POLL_MS;
                return;
            }
        } else if (now < round_at) {
            return;
        }
        if (!inj_armed(now) && !scan_on) return;
        inj_send_step(now);
        return;
    }
    /* S_SHADOW: a step is pending */
    if (leave_due && our_handle < 0) {
        /* the link closed by itself while our drop waited for room: there
         * is nothing left to drop. A silent link is looked for again; the
         * end of a run ends as if the drop had been answered */
        leave_due = 0;
        if (stall_leave) relink();
        else step_done(0, 0);
        return;
    }
    if (step >= ST_CONNECT && our_handle >= 0) { /* leaving: room only */
        leave_send(now);
        return;
    }
    if (!inj_armed(now)) return;
    inj_send_step(now);
}

static int inj_deadline(void)
{
    uint64_t now, t;

    if (st == S_DONE || st == S_FAIL) return -1;
    now = now_ms();
    if (st == S_WAITCC)        t = inj_sent_ms + CC_TIMEOUT;
    else if (st == S_WAITCONN) {
        if (conn_cancel_sent)     t = conn_cancel_ms + CC_TIMEOUT;
        else if (conn_cancel_due) t = now + CANCEL_POLL_MS;
        else                      t = inj_sent_ms + CONN_TIMEOUT;
    }
    else if (st == S_WAITATT)  t = att_sent_ms + ATT_TIMEOUT;
    else if (st == S_RUN) {
        uint64_t hb = last_hb_ms + HB_MS;
        t = (run_ms && run_until < hb) ? run_until : hb;
    }
    else if (st == S_GAP) {
        if (att_step == A_PAUSE) t = att_pause_until;
        else t = scan_on ? ((box_found && stop_after >= 2 && !switching) ? now : scan_until) : round_at;
    } else if (leave_due) {                      /* S_SHADOW: drop waits */
        t = now + CANCEL_POLL_MS;
    } else {                                     /* S_SHADOW: waiting to arm */
        uint64_t t1 = uart_open_ms + arm_ms;
        uint64_t t2 = last_bds_io + quiet_ms;
        uint64_t t3 = last_own_tx ? last_own_tx + OWN_GAP_MS : 0;
        t = t1 > t2 ? t1 : t2;
        if (t3 > t) t = t3;
    }
    if (control_path && step>=ST_SCAN_PARAMS && t>now+CONTROL_MS) t=now+CONTROL_MS;
    if (t <= now) return 0;
    if (t - now > 60000) return 60000;
    return (int)(t - now);
}

/* ---------------------------------------------------- rx stream filtering */

static int claims_opcode(uint16_t op)
{
    if (!le_claim) return 0;
    /* every LE opcode is ours: nothing on this car sends one. HCI_Disconnect
     * is shared with bds, so its reply is claimed only when the queue says
     * the next one answers a disconnect of ours. */
    if (op >= 0x2000 && op <= 0x20FF) return 1;
    if (op == OP_DISCONNECT) return disc_next_is_ours();
    return st == S_WAITCC && op == inj_op;
}

/* Stay mode, the link is gone (the box dropped it, or we did because it
 * went quiet): forget the box and scan for it again, the same rounds the
 * start-up made. Bounded, so a box that keeps dropping cannot keep us
 * busy for the whole of bds's life. */
static void relink(void)
{
    if (pin_parked || switching) {
        stall_leave=leave_due=conn_cancel_due=conn_cancel_sent=0;
        st=pin_parked ? S_RUN : S_GAP;
        step=ST_SCAN_PARAMS; round_at=now_ms();
        return;
    }
    if (++relinks > RELINK_MAX) {
        st = S_DONE;
        emit_mark("TPMS V3 RESULT: the link kept dropping - standing down");
        return;
    }
    stall_leave = leave_due = 0;
    conn_cancel_sent = conn_cancel_due = 0;
    ffe1_val = ffe1_cccd = 0;
    icar_val = icar_desc_end = icar_desc_from = 0;
    icar_profile = tw50_profile = 0;
    att_step = A_CHARS;
    inj_round = 0;
    fast_rounds = FAST_ROUNDS;
    st = S_GAP;
    round_at = now_ms() + relink_ms;
    emit_mark_u("looking for the box again, time ", (unsigned long)relinks);
    if (have_addr && !direct_failed) {
        direct_try = 1;
        box_found = 1;                   /* the address from before */
        step = ST_CONNECT;
        emit_mark("connecting straight to the address it had");
        emit_hb("connect");
    } else {
        direct_try = direct_failed = 0;
        box_found = 0;
        step = ST_SCAN_PARAMS;
        emit_hb("scan");
    }
}

/* why the link went, from Disconnection Complete: the trips up to 20 Oct
 * 2026 could not tell a box out of reach from a box that hung up */
static void say_drop_reason(unsigned r)
{
    emit_mark_u("disconnect reason ", r);
    if (r == 0x08)
        emit_mark("0x08 supervision timeout: the box went out of reach or "
                  "stopped answering");
    else if (r == 0x13)
        emit_mark("0x13: the box ended the link itself");
    else if (r == 0x16)
        emit_mark("0x16: the link was ended from this side");
    else if (r == 0x3E)
        emit_mark("0x3E: the link was never fully made");
}

static int rx_is_ours(const unsigned char *p, unsigned n)
{
    if (p[0] == 0x02) {                          /* ACL: by connection */
        if (our_handle < 0 || n < 5) return 0;
        return (int)((unsigned)(p[1] | (p[2] << 8)) & 0x0FFF) == our_handle;
    }
    if (p[0] != 0x04) return 0;
    if (p[1] == 0x0E && n >= 6) return claims_opcode((uint16_t)(p[4] | (p[5] << 8)));
    if (p[1] == 0x0F && n >= 7) return claims_opcode((uint16_t)(p[5] | (p[6] << 8)));
    if (p[1] == 0x05 && n >= 6)                  /* Disconnection Complete */
        return our_handle >= 0 &&
               (int)((unsigned)(p[4] | (p[5] << 8)) & 0x0FFF) == our_handle;
    /* Every LE event is ours, whatever the subtype. Trip 6 settled it: in
     * 272 commands bds never sends an LE opcode, so nothing else on this
     * UART can cause an LE event. Claiming the whole event code and not
     * just the four subtypes we parse matters because bds aborts on an
     * event it does not know, and with LE host support switched on the
     * chip may send subtypes we never asked for. */
    if (p[1] == 0x3E) return le_claim;
    return 0;
}

static void rx_desync(const char *why)
{
    if (!filt_fail) {
        filt_fail = 1;
        emit_mark2("FILTER STOPPED, pass-through from here: ", why);
        ff05_final(why);
    }
    if (rx_len) { out_push(rx_pkt, rx_len); rx_len = 0; rx_need = 0; }
    inj_abort("filter stopped");
}

/* A reply can only answer a command already on the wire, and whoever wrote
 * that command holds tx_busy until it has noted it (tx_feed for bds's,
 * disc_push for ours). Review of 24 Oct 2026, second pass: a reply read in
 * between was taken off the Disconnect queue and bds_outstanding first, and
 * the note then left both one too high for good. Taking and dropping the
 * lock first puts the note before the reply. Bounded as a bds write is;
 * past that the reply is read anyway. */
static void tx_settle(void)
{
    if (tx_lock_until(now_ms() + LOCK_WAIT_MS, LOCK_WAIT_MS)) tx_unlock();
}

static void rx_complete(void)
{
    unsigned char *p = rx_pkt;
    unsigned n = rx_len;
    char buf[160];
    unsigned o;

    if (p[0] == 0x04 && n >= 2 && (p[1] == 0x0E || p[1] == 0x0F)) tx_settle();

    switch (p[0]) {
    case 0x04: n_evt++; break;
    case 0x02: n_acl++; break;
    case 0x03: n_sco++; break;
    default: break;
    }

    {
        int ours = rx_is_ours(p, n);
        /* a Disconnect reply has been read, whoever it was for */
        if (p[0] == 0x04 &&
            ((p[1] == 0x0F && n >= 7 && (uint16_t)(p[5] | (p[6] << 8)) == OP_DISCONNECT) ||
             (p[1] == 0x0E && n >= 6 && (uint16_t)(p[4] | (p[5] << 8)) == OP_DISCONNECT)))
            disc_pop();
        if (!ours) goto not_ours;
    }
    {
        n_swallowed += n;
        if (p[0] == 0x02) {
            acl_in(p, n);
        } else if (p[1] == 0x3E && n >= 4 && p[3] == 0x02) {
            unsigned nrep = (n >= 5) ? p[4] : 0, i, off = 5;
            for (i = 0; i < nrep && off + 10 <= n; i++) {
                unsigned dlen = p[off + 8], rlen = 9 + dlen + 1;
                if (off + rlen > n) break;
                log_report(p + off, rlen);
                off += rlen;
            }
        } else if (p[1] == 0x3E && n >= 4 && p[3] == 0x01) {
            conn_complete(p, n);
        } else if (p[1] == 0x3E) {
            /* a subtype we never asked for: ours by elimination, noted and
             * dropped. It must not reach inj_reply, which reads a reply's
             * opcode and status out of 0x0E/0x0F and would misread this. */
            emit_pkt("# an LE event we did not ask for:", p, n < 4 ? n : 4);
        } else if (p[1] == 0x05) {
            emit_mark("the link to the box is down");
            if (n >= 7) say_drop_reason(p[6]);
            our_handle = -1;
            l2_len = l2_want = 0;
            emit_hb("absent");
            /* also while the status of our own drop is still owed: the link
             * is gone either way, and the status, when it comes, is taken
             * by the Disconnect queue */
            if (stay && (st == S_RUN || st == S_WAITATT || st == S_GAP ||
                         (st == S_WAITCC && stall_leave && step == ST_LEAVE)))
                relink();
        } else {
            inj_reply(p, n);
        }
        rx_len = 0; rx_need = 0;
        return;
    }
not_ours:

    /* a credit event may mention our link next to bds's: take ours out */
    if (p[0] == 0x04 && p[1] == 0x13 && rewrite_ncp(p, &n)) {
        n_swallowed += rx_len - n;
        if (!n) {
            emit_mark("credit event was all ours");
            rx_len = 0; rx_need = 0;
            return;
        }
        emit_mark("credit event rewritten, our link removed");
    }

    if (p[0] == 0x04) {
        /* the credit accounting is NOT part of the logging and must happen
         * whether or not this line is written: bds counts its outstanding
         * commands by the replies it sees, and so do we */
        int is_reply = (p[1] == 0x0E && n >= 6) || (p[1] == 0x0F && n >= 7);
        if (is_reply && bds_outstanding > 0) bds_outstanding--;
        /* the service pack's own writes, counted whether or not this line is
         * logged. 0x0E layout: 04 0E len ncmd op_lo op_hi status... */
        if (p[1] == 0x0E && n >= 7
            && (uint16_t)(p[4] | (p[5] << 8)) == OP_WRITE_MEM) {
            ff05_seen++;
            ff05_last_ms = now_ms();
            if (p[6] == 0x00) {
                ff05_ok++;
            } else {
                ff05_bad++;
                if (!ff05_bad_at) { ff05_bad_at = ff05_seen; ff05_bad_st = p[6]; }
            }
        }
        if (p[1] == 0x10 && n >= 4) {
            if (hw_logged < HW_LOG_MAX) {
                hw_logged++;
                emit_mark_u("HARDWARE ERROR event from the chip, code ",
                            (unsigned long)p[3]);
            }
        } else if (vs_logged < VS_LOG_MAX) {
            unsigned ix = 0;
            uint16_t op = 0;
            if (p[1] == 0x0E && n >= 7) { op = (uint16_t)(p[4] | (p[5] << 8)); ix = 6; }
            else if (p[1] == 0x0F && n >= 7) { op = (uint16_t)(p[5] | (p[6] << 8)); ix = 3; }
            if (ix && op != OP_WRITE_MEM
                && ((op & 0xFC00) == 0xFC00 || op == 0x0C03)) {
                if (vs_logged && op == vs_last_op && p[ix] == vs_last_st) {
                    vs_repeat++;
                } else {
                    if (vs_repeat) {
                        vs_logged++;
                        emit_mark_u("  ... and the same again, times ", vs_repeat);
                        vs_repeat = 0;
                    }
                    vs_last_op = op;
                    vs_last_st = p[ix];
                    vs_logged++;
                    o = put_ts(buf, 0);
                    o = put_str(buf, o, sizeof buf, "# init reply ");
                    o = put_hex16(buf, o, sizeof buf, op);
                    o = put_str(buf, o, sizeof buf, " status ");
                    o = put_hex8(buf, o, sizeof buf, p[ix]);
                    if (op == OP_VS_LE_ENABLE)
                        o = put_str(buf, o, sizeof buf, " (LE Enable, inside the pack)");
                    else if (op == 0x0C03)
                        o = put_str(buf, o, sizeof buf, " (HCI_Reset)");
                    buf[o++] = '\n';
                    emit(buf, o);
                }
            }
        }
        if (log_bds_line()) {
            o = put_ts(buf, 0);
            o = put_str(buf, o, sizeof buf, "C evt ");
            o = put_hex8(buf, o, sizeof buf, p[1]);
            o = put_str(buf, o, sizeof buf, " ");
            o = put_u(buf, o, sizeof buf, n);
            if (is_reply) {
                unsigned ix = (p[1] == 0x0E) ? 4 : 5;
                o = put_str(buf, o, sizeof buf, " cc=");
                o = put_hex16(buf, o, sizeof buf,
                              (unsigned)(p[ix] | (p[ix + 1] << 8)));
            }
            buf[o++] = '\n';
            emit(buf, o);
        } else if (!bds_log_capped) {
            bds_log_capped = 1;
            emit_mark_u("bds traffic lines capped, counters still exact: ",
                        bds_log_max);
        }
    }

    out_push(rx_pkt, n);
    rx_len = 0; rx_need = 0;
}

static void rx_byte(unsigned char b)
{
    if (filt_fail) return;
    if (rx_len >= PKT_MAX) { rx_desync("packet longer than the buffer"); return; }
    rx_pkt[rx_len++] = b;

    if (rx_len == 1) {
        if (b != 0x02 && b != 0x03 && b != 0x04) {
            rx_desync("unknown packet type byte");
            return;
        }
        rx_need = 0;
        return;
    }
    switch (rx_pkt[0]) {
    case 0x04: if (rx_len == 3) rx_need = 3u + rx_pkt[2]; break;
    case 0x02: if (rx_len == 5) rx_need = 5u + (unsigned)(rx_pkt[3] | (rx_pkt[4] << 8)); break;
    case 0x03: if (rx_len == 4) rx_need = 4u + rx_pkt[3]; break;
    default: break;
    }
    if (rx_need > PKT_MAX) { rx_desync("packet length out of range"); return; }
    if (rx_need && rx_len >= rx_need) rx_complete();
}

static void rx_feed(const unsigned char *p, unsigned n)
{
    rx_in_bytes += n;
    if (filt_fail) { out_push(p, n); return; }
    while (n--) {
        rx_byte(*p++);
        if (filt_fail) {
            if (n) out_push(p, n);
            return;
        }
    }
}

/* --------------------------------------------------------------- tx side */

static void tx_byte(unsigned char b)
{
    if (tx_lost) return;
    if (tx_len >= PKT_MAX) { tx_lost = 1; return; }
    tx_pkt[tx_len++] = b;
    if (tx_len == 1) {
        if (b != 0x01 && b != 0x02 && b != 0x03) { tx_lost = 1; return; }
        tx_need = 0;
        return;
    }
    switch (tx_pkt[0]) {
    case 0x01: if (tx_len == 4) tx_need = 4u + tx_pkt[3]; break;
    case 0x02: if (tx_len == 5) tx_need = 5u + (unsigned)(tx_pkt[3] | (tx_pkt[4] << 8)); break;
    case 0x03: if (tx_len == 4) tx_need = 4u + tx_pkt[3]; break;
    default: break;
    }
    if (tx_need > PKT_MAX) { tx_lost = 1; return; }
    if (tx_need && tx_len >= tx_need) {
        if (tx_pkt[0] == 0x01) {
            char buf[160];
            unsigned o = put_ts(buf, 0);
            unsigned op = (unsigned)(tx_pkt[1] | (tx_pkt[2] << 8));
            n_cmd_bds++;
            bds_outstanding++;
            if (op == OP_DISCONNECT) disc_push(0);
            if (log_bds_line()) {
                o = put_str(buf, o, sizeof buf, "H cmd ");
                o = put_hex16(buf, o, sizeof buf, op);
                o = put_str(buf, o, sizeof buf, " ");
                o = put_u(buf, o, sizeof buf, tx_len);
                buf[o++] = '\n';
                emit(buf, o);
            } else if (!bds_log_capped) {
                bds_log_capped = 1;
                emit_mark_u("bds traffic lines capped, counters still exact: ",
                            bds_log_max);
            }
        }
        tx_len = 0; tx_need = 0;
    }
}

static void tx_feed(const unsigned char *p, unsigned n)
{
    while (n--) tx_byte(*p++);
}

/* ------------------------------------------------------------- bootstrap */

typedef int     (*open_fn)  (const char *, int, ...);
typedef int     (*close_fn) (int);
typedef ssize_t (*read_fn)  (int, void *, size_t);
typedef ssize_t (*read_chk_fn)(int, void *, size_t, size_t);
typedef ssize_t (*write_fn) (int, const void *, size_t);
typedef ssize_t (*writev_fn)(int, const struct iovec *, int);
typedef int     (*poll_fn)  (struct pollfd *, nfds_t, int);
typedef int     (*fcntl_fn) (int, int, ...);

#define LAZY(fn, real, type) \
    static type get_##fn(void) { \
        if (!real) real = (type)dlsym(RTLD_NEXT, #fn); \
        return real; \
    }

LAZY(open,   real_open,   open_fn)
LAZY(close,  real_close,  close_fn)
LAZY(read,   real_read,   read_fn)
/* not LAZY: the symbol name is "__read_chk", not the accessor name */
static read_chk_fn get_read_chk(void)
{
    if (!real_read_chk)
        real_read_chk = (read_chk_fn)dlsym(RTLD_NEXT, "__read_chk");
    return real_read_chk;
}
LAZY(write,  real_write,  write_fn)
LAZY(writev, real_writev, writev_fn)
LAZY(poll,   real_poll,   poll_fn)
LAZY(fcntl,  real_fcntl,  fcntl_fn)

static void read_comm(char *out, unsigned cap)
{
    int fd = get_open() ? real_open("/proc/self/comm", O_RDONLY | O_CLOEXEC, 0) : -1;
    unsigned i = 0;
    out[0] = 0;
    if (fd < 0) return;
    if (real_read) {
        ssize_t n = real_read(fd, out, cap - 1);
        if (n > 0) {
            i = (unsigned)n;
            while (i && (out[i - 1] == '\n' || out[i - 1] == '\r')) i--;
        }
    }
    out[i] = 0;
    real_close(fd);
}

static unsigned long env_ul(const char *name, unsigned long def)
{
    const char *s = getenv(name);
    unsigned long v = 0;
    if (!s || !*s) return def;
    while (*s >= '0' && *s <= '9') v = v * 10 + (unsigned long)(*s++ - '0');
    return *s ? def : v;
}

static void read_stop(void)
{
    const char *s = getenv("TPMS_V3_STOP");
    if (!s || !*s) return;
    if (s[0] == 'q') stop_after = 0;             /* query */
    else if (s[0] == 's') stop_after = 1;        /* scan  */
    else if (s[0] == 'c') stop_after = 2;        /* connect */
    else stop_after = 3;                         /* all */
}

static void bootstrap(void)
{
    const char *env;
    char comm[20];

    if (ready) return;
    if (__sync_lock_test_and_set(&starting, 1)) return;

    get_open(); get_close(); get_read(); get_write(); get_writev(); get_poll();

    env = getenv("TPMS_UART"); if (env && *env) uart_path = env;
    env = getenv("TPMS_LOG");  if (env && *env) log_path = env;
    env = getenv("TPMS_FIFO"); if (env && *env) fifo_path = env;
    env = getenv("TPMS_V3_BTS");   if (env && *env) bts_path = env;
    env = getenv("TPMS_V3_PATCH"); if (env && *env) patch_path = env;
    env = getenv("TPMS_V3_WBS");   if (env && *env) wbs_path = env;
    arm_ms   = env_ul("TPMS_V3_ARMMS",   arm_ms);
    quiet_ms = env_ul("TPMS_V3_QUIETMS", quiet_ms);
    scan_ms  = env_ul("TPMS_V3_SCANMS",  scan_ms);
    active_scan = env_ul("TPMS_V3_ACTIVE_SCAN", 0) == 1;
    gap_ms   = env_ul("TPMS_V3_GAPMS",   gap_ms);
    run_ms   = env_ul("TPMS_V3_RUNMS",   run_ms);
    rounds_max = (int)env_ul("TPMS_V3_ROUNDS", (unsigned long)rounds_max);
    stall_ms = env_ul("TPMS_V3_STALLMS", stall_ms);
    relink_ms = env_ul("TPMS_V3_RELINKMS", relink_ms);
    stay = (run_ms == 0);
    swallow_max = env_ul("TPMS_V3_SWALLOW", swallow_max);
    if (!swallow_max) swallow_max = SWALLOW_MAX;
    bds_log_max = env_ul("TPMS_V3_BDSLOG", bds_log_max);
    le_host_knob = (int)env_ul("TPMS_V3_LEHOST", (unsigned long)le_host_knob);
    le_simul = (int)env_ul("TPMS_V3_LESIMUL", (unsigned long)le_simul);
    le_first = (int)env_ul("TPMS_V3_LEFIRST", (unsigned long)le_first);
    one_shot = (int)env_ul("TPMS_V3_ONESHOT", (unsigned long)one_shot);
    vsle = (int)env_ul("TPMS_V3_VSLE", (unsigned long)vsle);
    step = first_step();
    read_stop();
    discovery = env_ul("TPMS_V3_DISCOVERY",0)==1;
    env=getenv("TPMS_V3_PIN");
    pinned = !discovery && env && pin_parse(env);
    if (discovery || (env && !pinned)) stop_after=1; /* malformed never becomes auto */
    if (stay && !rounds_max) {
        control_path=getenv("TPMS_V3_CONTROL");
        default_active=env_ul("TPMS_V3_DEFAULT_ACTIVE",0)==1;
    }

    if (!real_open || !real_close || !real_read || !real_write || !real_writev) {
        active = 0;
        return;
    }

    log_fd = real_open(log_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (log_fd < 0) {
        mkdir(LOG_DIR, 0755);
        log_fd = real_open(log_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    }
    /* no fallback to flash: with no log we have no business touching the
     * chip, and a log on flash is what stalled bds on trip 14b */
    if (log_fd < 0) { active = 0; return; }
    { long sz = lseek(log_fd, 0, SEEK_END); log_size = sz < 0 ? 0 : sz; }

    pulse_fd = real_open(PULSE_PATH, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC,
                         0644);

    ready = 1;

    emit_mark("--- libtpms-v3 (scan, connect, read the TPMS box) ---");
    emit_line("glibc ", gnu_get_libc_version());
    read_comm(comm, sizeof comm);
    emit_line("comm ", comm[0] ? comm : "?");
    emit_line("uart ", uart_path);
    emit_mark_u("stop after (0 query 1 scan 2 connect 3 all): ",
                (unsigned long)stop_after);
    emit_mark_u("may switch LE host support on: ",
                (unsigned long)(le_host_knob ? 1 : 0));
    emit_mark_u("bds traffic lines to log: ", bds_log_max);
    emit_mark_u("stay connected for good (frames logged on change): ",
                (unsigned long)stay);
    emit_mark_u("second LE host parameter: ", (unsigned long)(le_simul ? 1 : 0));
    emit_mark_u("write LE host support first: ", (unsigned long)(le_first ? 1 : 0));
    emit_mark_u("stop after the first answer: ", (unsigned long)(one_shot ? 1 : 0));
    emit_mark_u("ask for TI LE Enable (0xFD5B): ", (unsigned long)(vsle ? 1 : 0));
    if (bts_path) {
        emit_line("bts swap armed: ", bts_path);
        emit_line("  replacing ", patch_path);
        emit_line("  standing down if bds opens ", wbs_path);
    } else {
        emit_mark("bts swap: off (bds reads the car's own service pack)");
    }
    env = getenv("TPMS_V3_TAG");
    if (env && *env) emit_line("tag ", env);
}

/* ---------------------------------------------------------------- hooks */
#ifndef TPMS_V3_UNIT

int open(const char *path, int flags, ...)
{
    int mode = 0, fd;
    if (flags & O_CREAT) {
        va_list ap; va_start(ap, flags); mode = va_arg(ap, int); va_end(ap);
    }
    bootstrap();

    /* Hand bds the spliced service pack instead of Mazda's. Read-only opens
     * only, and if ours will not open we fall straight through to the real
     * file - a missing or unreadable splice leaves the car exactly stock.
     * On this car the script is read with fopen(), so in practice the hook
     * below is the one that fires; this is here because a path that can be
     * opened two ways must be filtered both ways or the result is a trip
     * that cannot say what it tested. */
    if (want_bts(path, (flags & O_ACCMODE) == O_RDONLY && !(flags & O_CREAT))) {
        fd = get_open()(bts_path, flags, 0);
        if (fd >= 0) {
            bts_served = 1;
            if (ready) emit_line("bts swap: bds is reading ", bts_path);
            return fd;
        }
        if (ready) emit_line("bts swap FAILED, serving stock ", path);
    }

    fd = get_open()(path, flags, mode);

    if (fd >= 0 && path_eq(path, wbs_path)) wbs_standdown();

    if (fd >= 0 && path_is_uart(path) && uart_add(fd) && ready) {
        if (the_uart < 0) {
            the_uart = fd;
            disc_q_n = 0;
            uart_open_ms = now_ms();
            last_bds_io = uart_open_ms;
            emit_mark("uart open (filtering this fd)");
        } else {
            emit_mark("uart open (second fd: watched, not filtered)");
        }
    }
    return fd;
}

int open64(const char *path, int flags, ...)
{
    int mode = 0;
    if (flags & O_CREAT) {
        va_list ap; va_start(ap, flags); mode = va_arg(ap, int); va_end(ap);
    }
    return open(path, flags | O_LARGEFILE, mode);
}

/* The radio's service pack goes through here, not through open(): the
 * library that parses patchFile= imports fopen and fclose and nothing else.
 * We touch exactly two paths and pass every other call straight down - no
 * buffering, no wrapper FILE, no change to what bds gets back. */
static FILE *tp_fopen(const char *path, const char *mode, int big)
{
    FILE *f;

    bootstrap();
    if (!real_fopen)
        real_fopen = (FILE *(*)(const char *, const char *))
                     dlsym(RTLD_NEXT, "fopen");
    if (big && !real_fopen64)
        real_fopen64 = (FILE *(*)(const char *, const char *))
                       dlsym(RTLD_NEXT, "fopen64");
    {
        FILE *(*fn)(const char *, const char *) =
            (big && real_fopen64) ? real_fopen64 : real_fopen;
        if (!fn) return NULL;

        if (want_bts(path, mode_readonly(mode))) {
            f = fn(bts_path, mode);
            if (f) {
                bts_served = 1;
                if (ready) emit_line("bts swap: bds is reading ", bts_path);
                return f;
            }
            if (ready) emit_line("bts swap FAILED, serving stock ", path);
        }

        f = fn(path, mode);
    }
    if (f && path_eq(path, wbs_path)) wbs_standdown();
    return f;
}

FILE *fopen(const char *path, const char *mode)
{
    return tp_fopen(path, mode, 0);
}

FILE *fopen64(const char *path, const char *mode)
{
    return tp_fopen(path, mode, 1);
}

int close(int fd)
{
    bootstrap();
    if (fd >= 0 && uart_is(fd)) {
        uart_del(fd);
        if (fd == the_uart) {
            if ((scan_on || our_handle >= 0) && st != S_FAIL)
                inj_abort("uart closing while we are still on the air");
            the_uart = -1;
        }
        if (ready) emit_mark("uart close");
    }
    return get_close()(fd);
}

/* The body of the read hook. Reached through read() and through
 * __read_chk(): a toolchain built with _FORTIFY_SOURCE rewrites every
 * read() call whose destination bound it can prove into __read_chk,
 * which is a DIFFERENT symbol. Interposing only read() would let those
 * calls past the filter, and a stream filtered in some places and not
 * others desyncs. We cannot know how bds was built, so both entry
 * points are hooked. */
static ssize_t tp_read_body(int fd, void *buf, size_t count);

/* One flag guards the receive side - the parser, and the bytes held for
 * bds - because more than one of bds's threads reaches it: the notify
 * thread through select(), which reads the uart ahead of bds (see
 * uart_prefill), BlueGo's thread through read() and select(0), and the
 * init code through its own select-then-read. GCC builtins rather than
 * pthread, so the car's loader is asked for no symbol the v1 library did
 * not already need.
 *
 * Whoever finds it taken WAITS for it, briefly (rx_lock_wait). Trip 14b
 * (10 Oct 2026) is why: it used to be only tried, and the side that lost
 * reported "nothing yet" - read() said EAGAIN and select(0) said 0 - with
 * bytes for bds sitting in the out buffer. Stock bds can never see that,
 * and its notify thread treats exactly that as "pending, and nobody will
 * clear it": the reader stops for good. test_v3.c's rival thread caught it.
 * The holder never blocks: on bds's non-blocking fd the prefill and the
 * read body only look, parse and copy, the longest thing any holder does
 * is our own command write (TXPOLL_MS), and nothing touches flash any more.
 * (LOCK_WAIT_MS is defined with tx_busy, which waits the same.) */
static volatile int rx_busy;
static int rx_trylock(void) { return __sync_lock_test_and_set(&rx_busy, 1) == 0; }
static void rx_unlock(void) { __sync_lock_release(&rx_busy); }

/* a millisecond's sleep through poll, which we already use: usleep would
 * be one more libc symbol than the v1 library asked the car's loader for */
static void nap_1ms(void)
{
    if (get_poll()) real_poll(NULL, 0, 1);
}

static int rx_lock_wait(void)
{
    uint64_t end;
    if (rx_trylock()) return 1;
    end = now_ms() + LOCK_WAIT_MS;
    do {
        nap_1ms();
        if (rx_trylock()) return 1;
    } while (now_ms() < end);
    return 0;
}

static ssize_t tp_read(int fd, void *buf, size_t count)
{
    ssize_t n;
    int err;

    bootstrap();
    if (fd != the_uart || !ready) return tp_read_body(fd, buf, count);

    if (!rx_lock_wait()) { errno = EAGAIN; return -1; }
    n = tp_read_body(fd, buf, count);
    err = errno;
    rx_unlock();
    errno = err;
    return n;
}

static ssize_t tp_read_body(int fd, void *buf, size_t count)
{
    unsigned char tmp[RD_MAX];
    ssize_t n;
    int err, spins = 0;

    if (fd != the_uart || !ready || filt_fail) {
        if (fd == the_uart && ready && out_len() && count) {
            unsigned got = out_take((unsigned char *)buf, (unsigned)count);
            last_bds_io = now_ms();
            return (ssize_t)got;
        }
        n = get_read()(fd, buf, count);
        err = errno;
        if (n > 0 && fd == the_uart && ready) {
            last_bds_io = now_ms();
            rx_in_bytes += (unsigned long)n;
            rx_out_bytes += (unsigned long)n;
        }
        errno = err;
        return n;
    }
    if (!count) return get_read()(fd, buf, 0);

    for (;;) {
        if (out_len()) {
            unsigned got = out_take((unsigned char *)buf, (unsigned)count);
            last_bds_io = now_ms();
            return (ssize_t)got;
        }
        if (filt_fail) {
            n = get_read()(fd, buf, count);
            err = errno;
            if (n > 0) {
                last_bds_io = now_ms();
                rx_in_bytes += (unsigned long)n;
                rx_out_bytes += (unsigned long)n;
            }
            errno = err;
            return n;
        }

        inj_tick();

        /* THE RULE THIS HOOK LIVES BY: never make a read take longer than
         * it would have without us. Waiting here on our own business is
         * what broke the first v3 trip - bds drives a non-blocking fd from
         * an event loop, a read it expects to return at once took tens of
         * seconds, and its start-up watchdog fired ("Service bds was not
         * started during timeout (45000 ms)", five times).
         *
         * So we wait only when bds's own read would have blocked anyway,
         * and even then briefly. On a non-blocking fd we never wait at all:
         * the timer our state machine needs comes from the poll/select
         * hooks instead, where shortening a timeout is always safe. */
        /* once per run: which of the two paths below we are on. Worth a
         * line, because it decides what a wait inside read() can cost. */
        if (!rw_mode_logged && get_fcntl()) {
            int fl = real_fcntl(fd, F_GETFL);
            rw_mode_logged = 1;
            emit_mark(fl >= 0 && (fl & O_NONBLOCK)
                      ? "bds reads this fd non-blocking"
                      : "bds reads this fd blocking");
        }
        if (get_fcntl() && !(real_fcntl(fd, F_GETFL) & O_NONBLOCK) && get_poll()) {
            struct pollfd pf;
            int ms = inj_deadline();
            if (ms < 0 || ms > POLL_CAP) ms = POLL_CAP;
            pf.fd = fd; pf.events = POLLIN; pf.revents = 0;
            if (real_poll(&pf, 1, ms) == 0) continue;   /* still nothing */
        }

        {
            size_t want = count > RD_MAX ? RD_MAX : count;
            size_t room = OUT_MAX - PKT_MAX - 64;
            if (want > room) want = room;
            n = get_read()(fd, tmp, want);
            err = errno;
        }
        if (n == 0 && rx_len) {          /* input ended mid-packet */
            out_push(rx_pkt, rx_len);
            rx_len = 0; rx_need = 0;
            continue;
        }
        if (n <= 0) {
            if (out_len()) continue;
            errno = err;
            return n;
        }
        /* NOT last_bds_io: what arrives may all be ours, and our own
         * traffic must never look like bds being busy */
        rx_feed(tmp, (unsigned)n);
        /* guard against a stream that is endlessly ours and never bds's.
         * Counted on data, not on waiting, so a quiet uart can never
         * trip it however long the drive lasts. */
        if (!out_len() && (unsigned long)++spins > swallow_max)
            rx_desync("read loop ran away");
    }
}

ssize_t read(int fd, void *buf, size_t count)
{
    return tp_read(fd, buf, count);
}

/* The fortified read. Its only extra behaviour over read() is to abort
 * when count > buflen - the caller's own broken promise, not ours to
 * judge: that case goes to the real __read_chk so glibc keeps its exact
 * semantics, and if the symbol is not there we fail the call rather
 * than kill bds over it. */
ssize_t __read_chk(int fd, void *buf, size_t count, size_t buflen)
{
    bootstrap();
    if (count > buflen) {
        if (get_read_chk()) return real_read_chk(fd, buf, count, buflen);
        errno = EINVAL;
        return -1;
    }
    return tp_read(fd, buf, count);
}

#endif /* TPMS_V3_UNIT */

/* Read one bit out of an fd_set by hand. FD_ISSET expands to __FD_ELT,
 * which under _FORTIFY_SOURCE calls __fdelt_chk - and that symbol is
 * GLIBC_2.15, above the car's glibc 2.11 loader: the library would
 * simply fail to load and bds would never start. The --arm gate in
 * run_tests.sh caught exactly that. Doing the arithmetic ourselves
 * keeps the GLIBC_2.4 ceiling whatever the build flags are. */
static int fdset_has(const fd_set *set, int fd)
{
    const unsigned long *w = (const unsigned long *)(const void *)set;
    unsigned bits = 8u * (unsigned)sizeof *w;

    if (!set || fd < 0 || (unsigned)fd >= 8u * (unsigned)sizeof *set) return 0;
    return (w[(unsigned)fd / bits] >> ((unsigned)fd % bits)) & 1ul;
}

/* bds waits for the radio here, so this is where our own timer belongs.
 * Shortening someone's wait is always safe - every event loop must cope
 * with waking up early - whereas lengthening a read is what broke trip 5.
 * We never touch the fd set, only the timeout, and only downwards. */
static int clamp_wait(int timeout_ms, int watching_uart)
{
    int d;
    if (!watching_uart || !ready || filt_fail) return timeout_ms;
#ifndef TPMS_V3_UNIT
    /* read() already holds this lock. select/poll may be on another thread. */
    if (control_path && !rx_trylock()) return timeout_ms<0 || timeout_ms>CONTROL_MS ? CONTROL_MS : timeout_ms;
#endif
    inj_tick();
    d = inj_deadline();
#ifndef TPMS_V3_UNIT
    if (control_path) rx_unlock();
#endif
    if (d < 0) return timeout_ms;
    if (timeout_ms < 0 || d < timeout_ms) return d;
    return timeout_ms;
}

#ifndef TPMS_V3_UNIT

/* THE FREEZE, found in libjcibaseband.so on 10 Oct 2026 after trip 13.
 * bds's notify thread selects on the uart; when it is readable it sets a
 * "pending" flag and calls BlueGo, and it does not select again until a
 * read returns MORE THAN ZERO bytes - that is the only thing that clears
 * the flag. Our replies arrive alone, the read hook swallows them, the
 * read returns nothing, and bds never reads the radio again: trips 7, 9,
 * 10 and 12 stopped after one exchange, and trip 13, which stopped by
 * design, lost bds five minutes later when the phone came and bds's own
 * commands went unanswered ("HCI Failure Event, aborting BDS").
 *
 * So the contract select() makes to bds is kept here: the uart is reported
 * readable only when a read will return bytes. When the kernel says it is
 * readable we read it first, into the parser; what is ours stays with us,
 * what is bds's waits in the out buffer, and if nothing is bds's the uart
 * is reported as not ready - a shortened wait, which every loop copes
 * with. Bytes already held for bds are reported at once, even when the
 * kernel has nothing new, because bds's other read path asks select() with
 * a zero timeout before every read.
 *
 * Called with rx_busy held. Never blocks: each read is preceded by a
 * zero-timeout poll. Returns 1 when bds has something to read - held bytes,
 * or an end or error the fd must report itself - and 0 when not. */
static int uart_prefill(int fd)
{
    unsigned char tmp[RD_MAX];
    int spins = 0;

    for (;;) {
        struct pollfd pf;
        ssize_t n;
        int err;

        if (out_len()) return 1;
        if (filt_fail) return 1;            /* pass-through: bds reads it itself */
        if (!get_poll()) return 1;
        pf.fd = fd; pf.events = POLLIN; pf.revents = 0;
        if (real_poll(&pf, 1, 0) <= 0) return 0;
        if (!(pf.revents & POLLIN))
            return (pf.revents & (POLLHUP | POLLERR | POLLNVAL)) ? 1 : 0;
        {
            size_t want = RD_MAX, room = OUT_MAX - PKT_MAX - 64;
            if (want > room) want = room;
            n = get_read()(fd, tmp, want);
            err = errno;
        }
        if (n > 0) {
            rx_feed(tmp, (unsigned)n);
            if (!out_len() && (unsigned long)++spins > swallow_max)
                rx_desync("read loop ran away");
            continue;
        }
        if (n == 0) {                       /* the end: bds must see it */
            if (rx_len) { out_push(rx_pkt, rx_len); rx_len = 0; rx_need = 0; }
            return 1;
        }
        if (err == EINTR) continue;
        if (err == EAGAIN || err == EWOULDBLOCK) return out_len() ? 1 : 0;
        return 1;                           /* a real error: bds's read meets it */
    }
}

/* fd_set by hand, for the same reason as fdset_has */
static void fdset_bit(fd_set *set, int fd, int on)
{
    unsigned long *w = (unsigned long *)(void *)set;
    unsigned bits = 8u * (unsigned)sizeof *w;
    unsigned long m;

    if (!set || fd < 0 || (unsigned)fd >= 8u * (unsigned)sizeof *set) return;
    m = 1ul << ((unsigned)fd % bits);
    if (on) w[(unsigned)fd / bits] |= m;
    else w[(unsigned)fd / bits] &= ~m;
}

static void fdset_none(fd_set *set, int nfds)
{
    unsigned long *w = (unsigned long *)(void *)set;
    unsigned bits = 8u * (unsigned)sizeof *w, i, words;

    if (!set || nfds <= 0) return;
    words = ((unsigned)nfds + bits - 1) / bits;
    if (words > (unsigned)(sizeof *set / sizeof *w)) words = (unsigned)(sizeof *set / sizeof *w);
    for (i = 0; i < words; i++) w[i] = 0;
}

/* only the words nfds covers: a caller may hand in less than a whole fd_set */
static void fdset_copy(fd_set *dst, const fd_set *src, int nfds)
{
    unsigned long *d = (unsigned long *)(void *)dst;
    const unsigned long *s = (const unsigned long *)(const void *)src;
    unsigned bits = 8u * (unsigned)sizeof *d, i, words;

    if (!dst || !src || nfds <= 0) return;
    words = ((unsigned)nfds + bits - 1) / bits;
    if (words > (unsigned)(sizeof *dst / sizeof *d)) words = (unsigned)(sizeof *dst / sizeof *d);
    for (i = 0; i < words; i++) d[i] = s[i];
}

/* The deadline a wait of `ms` (after our clamp) ends at; 0 for "forever". */
static uint64_t wait_until(int ms)
{
    return ms < 0 ? 0 : now_ms() + (uint64_t)ms;
}

/* What is left of a wait, for the next round; -1 for "forever", and 0 once
 * it is spent. The clamp runs again each round: a reply the prefill just
 * parsed may have made our next command due. */
static int wait_left(uint64_t until)
{
    uint64_t now;
    if (!until) return clamp_wait(-1, 1);
    now = now_ms();
    if (now >= until) return 0;
    return clamp_wait((int)(until - now), 1);
}

int poll(struct pollfd *fds, nfds_t nfds, int timeout)
{
    int watching = 0, rc, t;
    nfds_t i, ui = 0;
    uint64_t until;
    bootstrap();

    if (fds && the_uart >= 0)
        for (i = 0; i < nfds; i++)
            if (fds[i].fd == the_uart && (fds[i].events & POLLIN)) {
                watching = 1; ui = i; break;
            }

    t = clamp_wait(timeout, watching);
    if (!watching || !ready) return get_poll()(fds, nfds, t);

    until = wait_until(t);
    for (;;) {
        int has = 0;
        if (!rx_lock_wait()) {                   /* a holder that never let go */
            for (i = 0; i < nfds; i++) fds[i].revents = 0;
            return 0;
        }
        if (out_len()) {
            rx_unlock();
            for (i = 0; i < nfds; i++) fds[i].revents = 0;
            fds[ui].revents = POLLIN;
            return 1;
        }
        rx_unlock();

        rc = get_poll()(fds, nfds, t);
        if (rc <= 0 || !(fds[ui].revents & POLLIN)) return rc;
        if (rx_lock_wait()) { has = uart_prefill(the_uart); rx_unlock(); }
        if (has) return rc;
        fds[ui].revents &= (short)~POLLIN;
        if (fds[ui].revents) return rc;
        if (--rc > 0) return rc;
        /* all of it was ours: wait out the rest of the caller's time */
        t = wait_left(until);
        if (t == 0) return 0;
    }
}

int select(int nfds, fd_set *r, fd_set *w, fd_set *e, struct timeval *tv)
{
    struct timeval our;
    fd_set r0, w0, e0;
    int watching, ms, rc;
    uint64_t until;
    bootstrap();

    if (!real_select) real_select = (select_fn)dlsym(RTLD_NEXT, "select");
    if (!real_select) { errno = ENOSYS; return -1; }

    watching = (r && the_uart >= 0 && the_uart < nfds && fdset_has(r, the_uart));
    if (!watching) return real_select(nfds, r, w, e, tv);

    ms = tv ? (int)(tv->tv_sec * 1000 + tv->tv_usec / 1000) : -1;
    ms = clamp_wait(ms, 1);
    if (!ready) {
        if (ms < 0) return real_select(nfds, r, w, e, tv);
        our.tv_sec = ms / 1000;
        our.tv_usec = (ms % 1000) * 1000;
        return real_select(nfds, r, w, e, &our);
    }

    /* select() overwrites the sets; a second round needs the caller's own */
    fdset_copy(&r0, r, nfds);
    fdset_copy(&w0, w, nfds);
    fdset_copy(&e0, e, nfds);
    until = wait_until(ms);
    for (;;) {
        int has = 0;
        if (!rx_lock_wait()) {                   /* a holder that never let go */
            fdset_none(r, nfds); fdset_none(w, nfds); fdset_none(e, nfds);
            return 0;
        }
        if (out_len()) {
            rx_unlock();
            fdset_none(r, nfds); fdset_none(w, nfds); fdset_none(e, nfds);
            fdset_bit(r, the_uart, 1);
            return 1;
        }
        rx_unlock();

        if (ms < 0) rc = real_select(nfds, r, w, e, NULL);
        else {
            our.tv_sec = ms / 1000;
            our.tv_usec = (ms % 1000) * 1000;
            rc = real_select(nfds, r, w, e, &our);
        }
        if (rc <= 0 || !fdset_has(r, the_uart)) return rc;
        if (rx_lock_wait()) { has = uart_prefill(the_uart); rx_unlock(); }
        if (has) return rc;
        fdset_bit(r, the_uart, 0);
        if (--rc > 0) return rc;
        /* all of it was ours: wait out the rest of the caller's time */
        ms = wait_left(until);
        if (ms == 0) return 0;
        fdset_copy(r, &r0, nfds);
        fdset_copy(w, &w0, nfds);
        fdset_copy(e, &e0, nfds);
    }
}

/* bds's write to the uart and our note of it are one step (see tx_busy) */
static int tx_lock_bds(int fd)
{
    if (fd < 0 || fd != the_uart || !active || !ready || filt_fail) return 0;
    return tx_lock_until(now_ms() + LOCK_WAIT_MS, LOCK_WAIT_MS);
}

ssize_t write(int fd, const void *buf, size_t count)
{
    ssize_t n;
    int err, locked;
    bootstrap();

    locked = tx_lock_bds(fd);
    n = get_write()(fd, buf, count);
    err = errno;
    if (n > 0 && uart_is(fd) && active && ready) {
        last_bds_io = now_ms();
        if (fd == the_uart && !filt_fail) tx_feed((const unsigned char *)buf, (unsigned)n);
    }
    if (locked) tx_unlock();
    errno = err;
    return n;
}

ssize_t writev(int fd, const struct iovec *iov, int iovcnt)
{
    ssize_t n;
    int err, locked;
    bootstrap();

    locked = tx_lock_bds(fd);
    n = get_writev()(fd, iov, iovcnt);
    err = errno;
    if (n > 0 && uart_is(fd) && active && ready) {
        last_bds_io = now_ms();
        if (fd == the_uart && !filt_fail) {
            size_t left = (size_t)n;
            int i;
            for (i = 0; i < iovcnt && left; i++) {
                size_t take = iov[i].iov_len < left ? iov[i].iov_len : left;
                tx_feed((const unsigned char *)iov[i].iov_base, (unsigned)take);
                left -= take;
            }
        }
    }
    if (locked) tx_unlock();
    errno = err;
    return n;
}

__attribute__((constructor))
static void v3_init(void)
{
    bootstrap();
}

__attribute__((destructor))
static void v3_fini(void)
{
    if (!ready) return;
    if (scan_on && !disable_sent) {
        static const unsigned char off[] = { 0x01, 0x0C, 0x20, 0x02, 0x00, 0x00 };
        disable_sent = 1;
        uart_send(off, sizeof off);
        emit_mark("exit: scan disable sent");
    }
    if (our_handle >= 0) {
        unsigned char d[7];
        d[0] = 0x01; d[1] = 0x06; d[2] = 0x04; d[3] = 0x03;
        d[4] = (unsigned char)(our_handle & 0xff);
        d[5] = (unsigned char)((our_handle >> 8) & 0x0f);
        d[6] = 0x13;
        uart_send(d, sizeof d);
        emit_mark("exit: disconnect sent");
    }
    emit_mark("--- summary ---");
    emit_count("evt", n_evt);
    emit_count("acl", n_acl);
    emit_count("sco", n_sco);
    emit_count("bdscmd", n_cmd_bds);
    emit_count("rxin", rx_in_bytes);
    emit_count("rxout", rx_out_bytes);
    emit_count("swallowed", n_swallowed);
    emit_count("reports", n_reports);
    emit_count("devices", seen_n);
    emit_count("boxfound", (unsigned long)box_found);
    emit_count("connected", (unsigned long)conn_made);
    emit_count("frames", n_frames);
    emit_count("sensorlines", n_sensor_lines);
    emit_count("fifodrop", n_fifo_drop);
    emit_count("creditrewrites", n_ncp_rewrite);
    emit_count("rounds", (unsigned long)inj_round);
    emit_count("step", (unsigned long)step);
    emit_count("lehostbit", (unsigned long)(le_host_bit < 0 ? 9 : le_host_bit));
    emit_count("lehostset", (unsigned long)(le_host_written ? 1 : 0));
    emit_count("vsleok", (unsigned long)(vsle_ok ? 1 : 0));
    emit_count("state", (unsigned long)st);
    emit_count("filterfail", (unsigned long)filt_fail);
    emit_count("txlost", (unsigned long)tx_lost);
    if (rx_invariant())
        emit_mark("byte invariant holds: bds saw every byte that was not ours");
    else
        emit_mark("BYTE INVARIANT BROKEN");
}

#endif /* TPMS_V3_UNIT */
