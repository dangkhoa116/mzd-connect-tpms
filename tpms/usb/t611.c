/*
 * t611.c - the T611 USB TPMS receiver for tpmsd.lua.
 * Copyright (c) 2026 Dang Khoa (dangkhoa116). MIT License.
 * SPDX-License-Identifier: MIT
 *
 * The receiver ("TPMS_USB_T611_VN", Android app com.syt.tmps 1.1) is a
 * CH9326 USB-HID-to-UART bridge, 1a86:e010, with the TPMS radio behind its
 * UART. Recovered from that APK (see ../T611.md):
 *   - interface class 3, interrupt IN 0x82 (32 bytes), interrupt OUT 0x02;
 *     every packet is [count, byte, byte...];
 *   - the UART is set with one HID SET_REPORT (output, id 0) on the control
 *     pipe: FF C7 82 D9 10 = 19200 baud, 8N1;
 *   - the UART speaks ASCII frames "$...#"; the app answers the receiver's
 *     "$P...#" with "$PS#".
 * Android does all this through UsbDeviceConnection; on the car the same
 * transfers go through usbfs (/dev/bus/usb), after usbhid lets go of the
 * interface. Nothing is decoded here: each frame goes to the daemon's FIFO
 * as "U <frame>", the same way libtpms-v3 hands it "C <hex>" lines, and
 * tpmsd.lua does the rest.
 *
 *   tpms-t611                         run on the car (FIFO /tmp/tpms/tpms.fifo)
 *   tpms-t611 --fifo PATH --sysfs DIR --usb DIR
 *   tpms-t611 --replay FILE           test: FILE has "R <hex>" input packets;
 *                                     lines go to stdout, what would be sent
 *                                     to the receiver to stderr ("S"/"W <hex>")
 *
 * Only 1a86:e010 is touched. Unplugged, it looks at sysfs every 3 s.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <linux/usbdevice_fs.h>

#define VID 0x1a86
#define PID 0xe010
#define EP_IN 0x82
#define EP_OUT 0x02
#define PKT 32
#define FRAME_MAX 40

static const char *fifo_path = "/tmp/tpms/tpms.fifo";
static const char *sysfs = "/sys/bus/usb/devices";
static const char *usbdir = "/dev/bus/usb";
static const char *replay = NULL;
static int fifo = -1;

/* ------------------------------------------------------------ output */

static double now_s(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

/* One line to the daemon. A FIFO with no reader yet, or a full one, drops
 * the line: the next frame comes within seconds anyway. */
static void emit(const char *fmt, ...)
{
    char line[128];
    va_list ap;
    int n;
    va_start(ap, fmt);
    n = vsnprintf(line, sizeof line - 1, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n > (int)sizeof line - 2) n = sizeof line - 2;
    line[n++] = '\n';
    if (replay) { fwrite(line, 1, n, stdout); return; }
    if (fifo < 0) fifo = open(fifo_path, O_WRONLY | O_NONBLOCK);
    if (fifo < 0) return;
    if (write(fifo, line, n) < 0 && errno != EAGAIN) {
        close(fifo);
        fifo = -1;
    }
}

/* ------------------------------------------------------------ device */

typedef struct {
    int fd;
    int ifno;
} dev_t611;

static int rd_hex(const char *dir, const char *name, unsigned *v)
{
    char p[512], b[32];
    FILE *f;
    snprintf(p, sizeof p, "%s/%s/%s", sysfs, dir, name);
    f = fopen(p, "r");
    if (!f) return -1;
    if (!fgets(b, sizeof b, f)) { fclose(f); return -1; }
    fclose(f);
    *v = (unsigned)strtoul(b, NULL, 16);
    return 0;
}

static int rd_dec(const char *dir, const char *name, unsigned *v)
{
    char p[512], b[32];
    FILE *f;
    snprintf(p, sizeof p, "%s/%s/%s", sysfs, dir, name);
    f = fopen(p, "r");
    if (!f) return -1;
    if (!fgets(b, sizeof b, f)) { fclose(f); return -1; }
    fclose(f);
    *v = (unsigned)strtoul(b, NULL, 10);
    return 0;
}

/* The receiver's usbfs node, or "" when it is not plugged in. */
static int find(char *node, size_t len)
{
    DIR *d = opendir(sysfs);
    struct dirent *e;
    unsigned v, p, bus, dev;
    node[0] = 0;
    if (!d) return -1;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' || strchr(e->d_name, ':')) continue;
        if (rd_hex(e->d_name, "idVendor", &v) || rd_hex(e->d_name, "idProduct", &p)) continue;
        if (v != VID || p != PID) continue;
        if (rd_dec(e->d_name, "busnum", &bus) || rd_dec(e->d_name, "devnum", &dev)) continue;
        snprintf(node, len, "%s/%03u/%03u", usbdir, bus, dev);
        break;
    }
    closedir(d);
    return node[0] ? 0 : -1;
}

static int ctl_config(dev_t611 *u)
{
    /* CH9326UARTDriver.SetConfig(8, 4, 1, 4): 19200 baud, 8 data bits,
     * no parity, 1 stop bit. */
    unsigned char cfg[PKT] = { 0xff, 0xc7, 0x82, 0xd9, 0x10 };
    struct usbdevfs_ctrltransfer c;
    memset(&c, 0, sizeof c);
    c.bRequestType = 0x21;      /* class, interface, host to device */
    c.bRequest = 0x09;          /* SET_REPORT */
    c.wValue = 0x0200;          /* output report, id 0 */
    c.wIndex = u->ifno;
    c.wLength = sizeof cfg;
    c.timeout = 300;
    c.data = cfg;
    if (replay) {
        int i;
        fprintf(stderr, "S ");
        for (i = 0; i < 5; i++) fprintf(stderr, "%02x", cfg[i]);
        fprintf(stderr, "\n");
        return 0;
    }
    return ioctl(u->fd, USBDEVFS_CONTROL, &c) < 0 ? -1 : 0;
}

static int send_cmd(dev_t611 *u, const char *s)
{
    unsigned char pkt[PKT];
    size_t n = strlen(s);
    struct usbdevfs_bulktransfer b;
    if (n > PKT - 1) n = PKT - 1;
    pkt[0] = (unsigned char)n;
    memcpy(pkt + 1, s, n);
    if (replay) {
        size_t i;
        fprintf(stderr, "W ");
        for (i = 0; i <= n; i++) fprintf(stderr, "%02x", pkt[i]);
        fprintf(stderr, "\n");
        return 0;
    }
    memset(&b, 0, sizeof b);
    b.ep = EP_OUT;
    b.len = n + 1;
    b.timeout = 1000;
    b.data = pkt;
    return ioctl(u->fd, USBDEVFS_BULK, &b) < 0 ? -1 : 0;
}

static int open_dev(dev_t611 *u, const char *node)
{
    struct usbdevfs_ioctl dis;
    u->ifno = 0;
    u->fd = open(node, O_RDWR);
    if (u->fd < 0) return -1;
    /* usbhid claimed it at plug-in; take the interface back from it */
    memset(&dis, 0, sizeof dis);
    dis.ifno = u->ifno;
    dis.ioctl_code = USBDEVFS_DISCONNECT;
    ioctl(u->fd, USBDEVFS_IOCTL, &dis);
    if (ioctl(u->fd, USBDEVFS_CLAIMINTERFACE, &u->ifno) < 0) {
        close(u->fd);
        u->fd = -1;
        return -1;
    }
    return 0;
}

static void close_dev(dev_t611 *u)
{
    struct usbdevfs_ioctl con;
    if (u->fd < 0) return;
    ioctl(u->fd, USBDEVFS_RELEASEINTERFACE, &u->ifno);
    /* hand it back to usbhid, as it was before us */
    memset(&con, 0, sizeof con);
    con.ifno = u->ifno;
    con.ioctl_code = USBDEVFS_CONNECT;
    ioctl(u->fd, USBDEVFS_IOCTL, &con);
    close(u->fd);
    u->fd = -1;
}

/* ------------------------------------------------------------ frames */

static char frame[FRAME_MAX + 1];
static int flen = -1;          /* -1: waiting for '$' */

static void on_byte(dev_t611 *u, unsigned char c)
{
    if (c == '$') { frame[0] = '$'; flen = 1; return; }
    if (flen < 0) return;
    if (c < 0x21 || c > 0x7e || flen >= FRAME_MAX) { flen = -1; return; }
    frame[flen++] = (char)c;
    if (c != '#') return;
    frame[flen] = 0;
    flen = -1;
    emit("U %s", frame);
    if (frame[1] == 'P') send_cmd(u, "$PS#");
}

static void on_packet(dev_t611 *u, const unsigned char *p, int n)
{
    int i, count;
    if (n < 1) return;
    count = p[0];
    if (count > n - 1) count = n - 1;
    for (i = 1; i <= count; i++) on_byte(u, p[i]);
}

/* What the app asks for when its screens open: the readings and the
 * receiver's own alarm limits. */
static void hello(dev_t611 *u)
{
    send_cmd(u, "$TO#");
    send_cmd(u, "$T5#");
}

/* ------------------------------------------------------------ main */

static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static int run_replay(void)
{
    dev_t611 u = { -1, 0 };
    char line[256];
    FILE *f = fopen(replay, "r");
    if (!f) { perror(replay); return 2; }
    ctl_config(&u);
    hello(&u);
    while (fgets(line, sizeof line, f)) {
        unsigned char pkt[PKT];
        int n = 0;
        char *s = line + 2;
        if (line[0] != 'R' || line[1] != ' ') continue;
        while (n < PKT && hexval(s[0]) >= 0 && hexval(s[1]) >= 0) {
            pkt[n++] = (unsigned char)(hexval(s[0]) * 16 + hexval(s[1]));
            s += 2;
        }
        on_packet(&u, pkt, n);
    }
    fclose(f);
    return 0;
}

int main(int argc, char **argv)
{
    int i;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--fifo") && i + 1 < argc) fifo_path = argv[++i];
        else if (!strcmp(argv[i], "--sysfs") && i + 1 < argc) sysfs = argv[++i];
        else if (!strcmp(argv[i], "--usb") && i + 1 < argc) usbdir = argv[++i];
        else if (!strcmp(argv[i], "--replay") && i + 1 < argc) replay = argv[++i];
        else { fprintf(stderr, "usage: %s [--fifo P] [--sysfs D] [--usb D] [--replay F]\n", argv[0]); return 2; }
    }
    if (replay) return run_replay();
    signal(SIGPIPE, SIG_IGN);

    for (;;) {
        char node[256];
        dev_t611 u = { -1, 0 };
        double last_rx, last_hello, last_alive;
        if (find(node, sizeof node) || open_dev(&u, node)) {
            sleep(3);
            continue;
        }
        if (ctl_config(&u)) emit("I t611 uart config failed");
        emit("I t611 attached %s", node);
        hello(&u);
        last_rx = last_hello = last_alive = now_s();
        flen = -1;
        for (;;) {
            unsigned char pkt[PKT];
            struct usbdevfs_bulktransfer b;
            int n;
            double t;
            memset(&b, 0, sizeof b);
            b.ep = EP_IN;
            b.len = PKT;
            b.timeout = 1000;
            b.data = pkt;
            n = ioctl(u.fd, USBDEVFS_BULK, &b);
            t = now_s();
            if (n > 0) {
                on_packet(&u, pkt, n);
                last_rx = t;
            } else if (errno != ETIMEDOUT && errno != EAGAIN && errno != EINTR) {
                break;                      /* unplugged, or usbfs gave up */
            }
            /* quiet for 30 s: ask again, at most every 30 s */
            if (t - last_rx > 30 && t - last_hello > 30) { hello(&u); last_hello = t; }
            /* the daemon writes data.json on each line; keep its age moving */
            if (t - last_alive >= 1) { emit("U ."); last_alive = t; }
        }
        close_dev(&u);
        emit("I t611 detached");
        sleep(2);
    }
}
