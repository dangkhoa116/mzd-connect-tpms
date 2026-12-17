# mzd-connect-tpms

Shows a dealer-fitted THACO TPMS receiver's tyre pressures and temperatures on
the Mazda Connect head unit of a 2025 Mazda CX-5 (CMU150, firmware 74.00.331),
as a "Tyre pressure (TPMS)" entry in Applications, with no extra hardware.

*Tiếng Việt ở bên dưới.*

## How it works

```
THACO box --BLE--> the car's own Bluetooth chip --(libtpms-v3 inside bds)-->
    /tmp/tpms/tpms.fifo --> tpmsd.lua --> /tmp/tpms/data.json --> tpms.js (HMI)
```

- **`tpms/v3/`**: an LD_PRELOAD library for the car's Bluetooth daemon (`bds`).
  It sits on bds's HCI UART as a transparent multiplexer. It finds the box,
  connects over LE and reads the `FFE0`/`FFE1` stream, and removes its own
  traffic before bds reads. On every bds start it hands bds TI's own BLE
  add-on for this ROM, spliced into the car's init script (`ble.bts`). That
  pack is a RAM patch, and a power cycle undoes it. `tpms/v3/README.md` has the
  design and the rules every hook into bds must keep.
- **`tpms/daemon/`**: `tpmsd.lua` decodes the frames into `data.json`, and
  `tpms-cmd.lua` saves settings and tyre rotation (loopback port 8766), and
  pushes `data.json` to the screen over one WebSocket (`GET /ws`); the
  screen falls back to XHR polls when the socket is closed or quiet (no
  `<script>` polls since 1.0.3: they grew the car's browser). The
  frame format is in `tpms/PROTOCOL.md`. `tpms/decoder.py` is the reference
  decoder, and its output defines the `data.json` schema.
- **`tpms/hmi/`**: the screen. It is ES5 for the car's Opera 12 and uses the
  HMI's own controls: List2 settings, the Ump3 button bar and the status-bar
  notification. It is loaded through `developer_mode_GuiConfig.js`, so no HMI
  file is edited.
- **`tpms/install/`**: install and rollback, for the touch screen or the
  terminal, and the kit builder.

The Home and CarPlay widgets keep their own iframes. If a focus return fails
during a screen change, the existing 300 ms screen watcher retries it while
one of those frames still owns focus, including with unchanged data or hidden
widgets. It leaves other add-ons' focus alone. The regression fixture uses
the private firmware's stock Multicontroller; see
[`VALIDATION-FOCUS-CONTEXT.md`](VALIDATION-FOCUS-CONTEXT.md) for PC/Opera
evidence and the vehicle checks still required. Version 1.0.6 packages this
focus recovery change; vehicle acceptance is still pending.

TPMS marks its native status-bar requests with `appData: "tpms-notice"`.
When the updated Traffic add-on is also loaded, these requests share its
isolated native SbnCtrl drawing document. TPMS's warning conditions, reminder
interval, beep, queue priority and five-second display stay unchanged.
Without that optional renderer, the stock Mazda factory handles the request.
Four combined 25-minute ARM Opera emulator runs completed with the updated
Traffic renderer. Residual RSS growth of about 0.15–0.25 MiB/min remains;
this is not a zero-growth claim or physical-vehicle acceptance.

### Other brands: sensors that broadcast

Many cheap BLE TPMS sensors need no receiver box, because each sensor
broadcasts its own readings. While the library scans and no THACO box is
connected, it passes such sensors' advertising data to the daemon as `A`
lines. It does not decode them and does not connect to them. `tpmsd.lua`
decodes them by brand. Three formats are supported so far. TP630 and BR
are published with a real capture; VIETMAP is recovered from an app and has
no capture yet:

| Brand | How it is recognised | Readings |
| --- | --- | --- |
| **TP630** (ZEEPIN and many "BLE TPMS" sensors) | manufacturer data `00 01` + 16 bytes | pressure (Pa), temperature, battery %, alarm, sensor number. Over 6.5 bar or outside −40..125 °C is shown as invalid (1.0.9) |
| **BR** | name `BR` or service `0x27A5` | absolute pressure (0.1 psi); displayed gauge pressure is **estimated (~)** using an atmospheric offset; temperature, voltage, status |
| **VIETMAP** BT10 (experimental, 1.0.8) | iBeacon `02 15` with UUID `858c8986-eb10-41b2-b39e-81bf7734b6eb` (Malide TPMS SDK in the VIETMAP Live app) | pressure (2.5 kPa steps), temperature; no battery or alarm in the beacon. See [VIETMAP.md](tpms/VIETMAP.md) |

**Settings → TPMS devices → Individual sensors · 1 wheel** lists every sensor heard in the last 10 minutes,
with its brand, the last four digits of its id and its pressure. Tap one and
choose its wheel. The choice is saved in `/data_persist/tpms/sensors`, and
from then on the tyre screen, the widget and the notifications use those
sensors instead of the box. **Automatic connection** returns to the default receiver search on the software route.

A sensor the library let through but no decoder knows shows up greyed as
"Unknown brand". Its raw data is kept in `/tmp/tpms/unknown-tpms.log`, so
its format can be added from a real capture.

A GATT connection stops scanning. The single-use scan below keeps the radio available for discovery. The scan runs 15 ms in every 320 ms, so a sensor is
heard at most about once per scan window. None of this has been tried on the
car yet.

### Select one BLE receiver (experimental branch)

On the native Mazda settings screen with the software route, open
**TPMS devices → Receivers · 4 wheels → Scan BLE devices** while parked.
When **Scan now** is shown, confirm to pause tyre readings for up to two
minutes. Compare names and address suffixes with the vendor app. Choose a
connectable public or static receiver and confirm its profile. The radio
switches in the running Bluetooth service. Check for valid wheel readings.
**Stop scan**, Back from the list or the timeout restores the previous
selection. Automatic mode can pick a different nearby receiver.
For a broadcasting sensor, use **Individual sensors · 1 wheel** and assign
each wheel. The radio keeps scanning after the first assignment.
Without live radio confirmation, the fallback offers a scan on the next
start. Follow the restart prompt if shown. This is experimental on the CMU.

**Saved receiver** changes the profile or forgets the device. **Detect profile**
keeps the address pinned and requires a unique GATT match. **Automatic connection**
clears the selection, including any 70mai or individual wheel assignments.
Use automatic mode and cancel any scan before downgrading. Older versions
do not enforce the address filter. See the [selection spec and test limits](tpms/SPEC-BLE-RECEIVER-SELECTION.md).

### ICAR receivers (experimental)

Local review revision: [hardware checklist and ICAR display guard](tpms/ICAR.md)
and [70mai checklist](tpms/70MAI.md) remain unverified on real
receivers/CMU. Synthetic tests are not hardware acceptance. BR pressures are
explicitly **estimated**, marked `~`, with a configurable atmospheric offset;
see [BR conversion and per-wheel freshness](tpms/BR.md). Stale individual
wheels are dimmed/labelled independently, even while another wheel is fresh.

For hardware-path tests without a real receiver, the
[ESP32-C3 SuperMini simulator](tpms/tools/c3-simulator/README-VI.md) can act
as one synthetic THACO, ICAR or 70mai receiver at a time. It tests the car's
actual BLE path; it does not establish compatibility with a real ICAR/70mai box.

The connected receiver path now supports the ICAR APK's FFE4 notification /
FC-XOR protocol, with four-wheel pressure and temperature, existing display
rotation and alerts. Default automatic discovery retains THACO FFE1 precedence.
A manually selected ICAR can omit FFE0 in advertising but must expose an FFE0
service with FFE4 notify and a valid CCCD. The app sends no pairing or setup
commands to ICAR. FC08 and FC09 were checked against APK code and **synthetic
frames**. J31 and C340 still need real receiver captures and vehicle trials.
See [ICAR format, selection and trial limitations](tpms/ICAR.md).

### VIETMAP TW50 receiver (experimental, 1.0.9)

The car also connects to a receiver named `Vietmap TPMS`, the VIETMAP TW50.
It switches on the receiver's FFE2 notifications and writes nothing else: no
key check, reads or settings. It shows the four wheels' pressure and
temperature, and the low-battery mark. The format was recovered from the
VIETMAP Live app, with synthetic tests only. No receiver capture or car
trial exists yet.

The receiver probably takes one connection at a time, so the car and the
phone app cannot both hold it. See [VIETMAP.md](tpms/VIETMAP.md) and the
analysis in [TW50.md](tpms/TW50.md).

1.0.13 (8 Dec 2026, review [pc]): two gaps the 1.0.12 review found.
`--keep-route` also keeps the software route once bds is stock again (the
Store's Remove ran `tpms-rollback.sh`, or a reflash), by the route file left
behind: 1.0.12 put that car on the board route, said DONE and showed no tyres.
With the trial wrapper still armed it now refuses instead of installing the
board route over it. A `--sw` install over a stock bds that differs from
`tpms-backup/bds` (a backup taken under an earlier firmware) sets that one
aside as `bds.old` and backs up the current bds; before, a failed install, or
a later rollback, put the old firmware's bds back. `test_install.py` [pc],
7 new checks (6 fail on 1.0.12); 171 ok under the car's BusyBox 1.19.2.

1.0.12 (7 Dec 2026, reported): MZD Store's update to 1.0.11 failed on a car
with the software route: the Store runs `tpms-install.sh --yes`, which installs
the board route, and the installer refuses a board install over the bds
wrapper ("Or install the software route with --sw", Store report
20261207-01). Nothing was changed on the car. New `--keep-route`: when our
wrapper is in bds the update keeps the software route, any other car gets the
board route as before; the Store's TPMS entry passes it. `--yes` alone still
refuses. `tpms/install/test_install.py` [pc], 4 new checks, all fail on 1.0.11.

1.0.11 (4 Dec 2026, reported): after a factory reset of the screen the TPMS
row was gone from Applications for good. The reset deletes `/data/*` at the
next boot ([fw] `/sbin/init_cmu`), the screen loader file with it, while
`/data_persist/tpms` and the boot hook stay. `tpms-boot.sh` now puts its block
back (every other line kept) before its start delay, so the row returns on
that boot or the next. `tpms/install/test_loader_repair.py` [pc], 8 tests,
all fail on 1.0.10.

1.0.10 (REVIEW-1.0.9): a device the car connects to that turns out to have
no stream of ours (a TW50 seen only by FFE0, a stranger in a car park) no
longer stops TPMS until bds restarts. The car drops it, passes over that
address for the rest of the bds start and scans on. A TW50 temperature
outside −40..125 °C is shown as invalid, and its warning code is kept raw in
`data.json` (`warn`). A THACO frame with no reading in it (the box's "no
sensor yet" status, battery, limits) no longer makes old pressures look new.

### 70mai T01/T02 receivers (experimental)

**Settings → TPMS devices → Receivers · 4 wheels** lists candidate receivers heard
recently. Select the receiver's MAC once; it is saved across restarts. One
receiver provides all four wheels, so do not assign it as an individual
sensor on the individual-sensor wheel assignment page. **Use THACO receiver** clears that selection (and
any learned individual sensors). Learning an individual sensor switches back
to the individual-sensor source. Tyre rotation works for each source.

This implementation reads manufacturer advertising data only; it never
connects to, binds, configures or updates the 70mai receiver. Use the official
app to pair the valves. Old readings are retained when reception stops.
The existing THACO connection behavior is unchanged: once connected to a
THACO box, the radio stops scanning and cannot discover 70mai receivers.
Use **Scan now** to release the TPMS link temporarily. Selecting a 70mai
receiver enables scan-only reception so nearby THACO/ICAR boxes cannot
take over. Clear the selection to return to automatic connection.

The format was recovered from the user-provided 70mai Android app 4.4.0
(device names `70mai_t01_` / `70mai_t02_`). One real receiver has since been
captured on a PC (27 Oct 2026, `70mai_t01_4c71`, Windows Bluetooth):
company ID `0x0059`, a 27-byte manufacturer payload whose embedded MAC
matches the advertiser, decoded by the unchanged Python and Lua decoders to
2.4–2.5 bar / 36–38 °C, and rendered by the stock HMI in the emulator
([capture notes](VALIDATION-70MAI-REAL-2026-10-27.md),
`tpms/fixtures/70mai-t01-real-2026-10-27.json`). That is one device and not
a CMU trial: the values were not compared with the official app, and
Windows merges advertising and scan responses, so whether the data needs
active scanning is still unknown. Detection still requires a 24–27-byte
manufacturer payload whose embedded MAC matches the advertiser; one capture
does not make `0x0059` an allow-list, so this remains a candidate signature,
not proof of brand. If the receiver only puts the complete data in a scan
response, passive discovery can miss it.
See [the format and trial notes](tpms/70MAI.md) for the explicit active-scan
opt-in before first discovery. ICAR/THACO and BR now also accept the full
Bluetooth base UUID encoding; selected devices survive a crowded scan cache.

## Safety

- The library gets one bds start per boot. If bds starts again in the same
  boot (it crashed, hung and was killed by the watchdog, or was restarted),
  the rest of that boot runs stock bds, so the car cannot bootloop. The next
  boot tries again by itself: short drives and reboots never switch TPMS off.
- Dry run by default. Backups go to `/data_persist` and the stick. The restore
  is byte-verified. `tpms-rollback.sh --off` is a one-command kill switch.
- The library never logs bds's UART payload bytes (they carry pairing keys).
- Never use MZD-AIO on this firmware.

## Install

You need root on the head unit (see mzd-evo/mzd-connect-1-root).

1. Build the kit onto the stick: `python tpms/install/build-kit.py E:\`.
2. Car parked, engine on, THACO phone app closed. Insert the stick, tap
   install on Mazda's update dialog, then **CAI DAT → CAI DAT** (on a stick
   with other kits too: **CAI DAT → TPMS → CAI DAT**).
3. Remove the stick. The head unit restarts by itself. If TPMS or
   Bluetooth is not back after that, do a real power-down: ignition off,
   door open, screen dark, then 30 s. Start again.

The step cards are `tpms/install/TPMS-INSTALL-STEPS.txt` (with a terminal
fallback) and `TPMS-UNINSTALL-STEPS.txt`. To uninstall, insert the stick and
choose **CAI DAT → GO BO** (**CAI DAT → TPMS → GO BO** with other kits on
the stick); it restarts by itself too.

For diagnostics, choose **Log** on the first USB menu and wait for completion.
One `cmu-logs-*` folder contains available CMU, TPMS and SpeedMap evidence,
with privacy filters and size limits. **HUY** only exits. See `LOG-STEPS.txt`.

### Building the kit

For sharing a USB with other installers, or preparing encrypted app payloads
behind one menu, see [the shared/encrypted kit guide](tpms/install/ENCRYPTED-SHARED-KIT.md).
The ordinary TPMS ZIP is not encrypted; merging release ZIPs by overwriting
their shared files can invalidate the kit checksums.

The standalone [encrypted 1.0.6 USB kit](https://github.com/dangkhoa116/mzd-connect-tpms/releases/tag/v1.0.6)
is a separate release asset with an authenticated author notice inside its
payload. See [its packaging validation](VALIDATION-ENCRYPTED-KIT-1.0.6.md)
for source hashes, ARM fixture tests and vehicle limitations.

Two inputs are not in this repo:

- **`ble.bts`**: `python tpms/tools/bts-splice.py TI128x_INIT.bts
  TIInit_10.6.15.bts TI128x-INIT-BLE.bts`. The first file is the car's
  `/jci/bds/TI128x_INIT.bts`. The second is TI's public pack
  (github.com/TI-ECS/bt-firmware). Keep the result outside the repo, because
  it contains Mazda's script verbatim. Set `TPMS_BLE_BTS` to it, or leave it
  in `~/Downloads/bts-keep/`.
- **The TouchTune trigger files** (GPL-3.0, Miatafy), for the touch install.
  Set `TPMS_TOUCHTUNE` to the complete folder: the `.up` trigger,
  `jci-autoupdate`, `LAUNCHER.NAME`, `TOUCHTUNE.ID`, `LICENSE`, `NOTICE`,
  `SOURCE.txt`, `js/`, `css/`, `mp3/`, `go.sh`, `dev.html`, `mp3title.txt`.

The builder now requires both inputs and refuses missing inputs before writing.
It includes the root library/BTS copies, `CREDITS.txt`, `VERSION` and
`TPMS-BUILD-INFO.txt` (version, branch, commit), then writes
`TPMS-SHA256SUMS.txt` last, with sorted relative paths and LF endings. Both
names are TPMS's own (since 1.0.7): another kit unpacked onto the same stick
may bring a `SHA256SUMS.txt` or `BUILD-INFO.txt` of its own. The list covers
TPMS's files only - its scripts and step cards, `tpms-kit/`, the root
library/BTS and the build record - not the shared launcher
(`install-patches.sh`, which keeps the newest of its kind), TouchTune's trigger
and assets, the shared Log collector (`cmu-logs.sh`, `LOG-STEPS.txt`) or the
common names `VERSION` and `CREDITS.txt`. The author's line is in every TPMS
script, which the list does cover. Use a clean output folder for release zips.

### USB kit integrity

Before installing or switching off an armed trial, the touch installer checks
SHA-256 for every manifest entry, plus a required file list compiled into
`tpms-kit-check.sh`. It reports `CHANGED`, `MISSING` and `UNLISTED` paths in
`tpms-touch.log`; a damaged kit shows **BO CAI BI SUA / kit modified**, then
returns **12** with a bilingual popup naming an affected file. No car files,
watchdog setting or trial are changed on this refusal. Download the original
kit and unpack it to a clean USB. This also catches incomplete copies,
truncation and Windows CRLF conversion.

**GO BO** can still remove TPMS if its own `tpms-rollback.sh` verifies clean.
An altered, missing or unlisted rollback is blocked; a missing or unreadable
manifest/checker cannot establish a healthy rollback and blocks removal too.
Terminal installation checks by default, including dry runs. Developers editing
a USB kit can pass `--no-kit-check` to `tpms-install.sh`; the touch installer
never uses this bypass. The existing wrapper signature and LF checks remain.
The Log button also saves the current report as `tpms/kit-check.txt` and build
metadata in the diagnostics folder.

The checker is read-only and reads each manifest line itself; it does **not**
use `sha256sum -c`. It uses `sha256sum` when available, or `openssl dgst -sha256`.
The locally extracted firmware's BusyBox 1.19.2 lacks the SHA applet and its
rootfs lacks `/usr/bin/sha256sum`; the car OpenSSL fallback is tested under qemu.

**This detects corruption or edits; it does not authenticate a kit.** Someone
who changes files and regenerates `TPMS-SHA256SUMS.txt`, or changes the checker,
can pass. The 02 November 2026 incident would have been detected because the
edited kit retained its original manifest. No customer package is committed:
tests reproduce the edits on builder-created fixtures. Digital signing is
possible future work only if the owner wants a trusted verification mechanism;
shipping a signature-checking script alone cannot protect the first install,
since that script can also be changed.

## Tests

```
python tpms/decoder.py                                    # decoder self-test
python tpms/daemon/test_tpmsd.py                          # tpmsd.lua under Lua 5.1 (pip install lupa)
python tpms/daemon/test_tw50.py                           # TW50 vectors, tpmsd.lua = decoder.py
python tpms/daemon/test_review_109.py                     # THACO frames without a reading, real capture
node tpms/hmi/test_feed_ws.js                             # the screen's feed: WebSocket, polls behind it
node tpms/hmi/test_prefs.js                               # saved settings win over a frozen browser storage
python tpms/hmi/sim_check_frames.py                       # home widget / CarPlay box in frames, HMI simulator (TPMS_SIM=...)
python tpms/hmi/test_focus_context.py                     # missed focus return + stock firmware commander (TPMS_MULTICONTROLLER=...)
node tpms/hmi/test_receivers.js
python tpms/tools/test_bts_splice.py
BUSYBOX=busybox.exe python tpms/tools/test-hci-probe.py   # busybox-w32
# in WSL:
BUSYBOX=none python3 tpms/install/test_kit_check.py       # kit corruption + touch/terminal refusal
BUSYBOX=none python3 tpms/install/test_install.py         # installer, fake CMU, failure injection
BUSYBOX=none python3 tpms/install/test_wrapper.py         # the bds wrapper
python3 tpms/install/test_loader_repair.py                # loader back after a factory reset
python3 tpms/daemon/test_ws_service.py                    # GET /ws on the car's tcpsvd + Lua (CMU rootfs, binfmt)
python3 tpms/install/test_cmu_logs.py                     # shared Log menu/collector, fake CMU
sh tpms/v3/run_tests.sh --arm                             # library unit + end-to-end, ARM build gate
ASH="busybox sh" sh tpms/v3/dry_run.sh                    # as root: tpms-v3.sh against a fake CMU
```

Do not run `test_install.py` under a full Linux BusyBox with standalone
applets: its own `mount` can ignore the stub and remount your root read-only.
The suite checks command resolution and refuses that configuration. The car's
`~/carbb` shell honors PATH stubs. To test with the extracted CMU OpenSSL too,
create a wrapper outside the repo (adjust rootfs paths as needed):

```sh
#!/bin/sh
exec qemu-arm -L "$HOME/carroot" \
  -E LD_LIBRARY_PATH=/home/linux/mazda/firmware/rootfs/usr/lib \
  -E OPENSSL_CONF=/dev/null \
  /home/linux/mazda/firmware/rootfs/usr/bin/openssl "$@"
```

Run both suites with `BUSYBOX=$HOME/carbb CAR_OPENSSL=/path/to/that-wrapper`.
`CAR_OPENSSL` makes the fixtures hide the PC SHA binary and use the car's
OpenSSL under qemu. Other host tools still provide fixture plumbing. This is
a fake CMU test, not a vehicle trial.

## Version

`tpms/VERSION` holds the version (x.y.z), and each release is tagged `vx.y.z`.
The car shows it in Settings > About, and the touch installer shows the
stick's version in its title and the installed one in its status line. To bump
it, change `tpms/VERSION` and `TPMS_VERSION` in `tpms/hmi/tpms.js` together:
`build-kit.py` refuses a kit where they differ.

## License

All rights reserved, © 2026 Dang Khoa (dangkhoa116): no copying, redistribution
or modification without the author's written permission. See [LICENSE](LICENSE).
Third-party parts (TouchTune GPL-3.0 and others) keep their own licenses.
Mazda, Mazda Connect and CX-5 are
trademarks of Mazda Motor Corporation. THACO is a trademark of its owner.
This project is not affiliated with either.

---

## Tiếng Việt

Hiện áp suất và nhiệt độ lốp từ bộ TPMS THACO trên màn hình Mazda Connect của
CX-5 2025 (CMU150, firmware 74.00.331). Ứng dụng nằm ở mục "Tyre pressure
(TPMS)" trong Applications và không cần thêm phần cứng: chip Bluetooth của xe
tự đọc bộ thu.

**Cài:**
1. `python tpms/install/build-kit.py E:\` để chép bộ cài ra USB.
2. Đỗ xe, nổ máy, đóng hẳn app THACO. Cắm USB, bấm cài đặt trên hộp thoại
   cập nhật của Mazda, rồi chọn **CAI DAT → CAI DAT** (USB có thêm bộ cài
   khác thì: **CAI DAT → TPMS → CAI DAT**).
3. Rút USB. Màn hình tự khởi động lại. Nếu sau đó TPMS hay Bluetooth không
   lên thì **tắt nguồn thật**: tắt máy, mở cửa, đợi màn hình tối hẳn, thêm
   30 giây, rồi nổ máy lại.

**Gỡ:** cắm USB, chọn **CAI DAT → GO BO** (USB có thêm bộ cài khác thì
**CAI DAT → TPMS → GO BO**), xe cũng tự khởi động lại.

**Kiểm tra bộ cài:** trước CAI DAT, bộ cài đối chiếu SHA-256 và danh sách file
bắt buộc trong code. Nếu bị sửa, thiếu file, chép hỏng hoặc đổi sang CRLF,
log ghi `CHANGED` / `MISSING` / `UNLISTED` cùng tên file; popup trả mã 12 và
không đổi gì trên xe. Tải lại bộ gốc, giải nén vào USB sạch. GO BO vẫn chạy
nếu chính script gỡ được xác minh còn nguyên. Nút Log lưu `tpms/kit-check.txt`.

Đây là phát hiện lỗi/sửa file, **không chống giả mạo**: sửa file rồi tạo lại
`TPMS-SHA256SUMS.txt`, hoặc sửa luôn script kiểm tra, vẫn có thể qua. Vụ 02/11/2026
bị bắt được vì danh sách hash cũ còn nguyên. Không triển khai ký số ở đây;
script kiểm tra chữ ký cũng có thể bị sửa trong lần cài đầu.

**Lấy log:** chọn **Log** ở màn hình USB đầu tiên, đợi báo xong. Thư mục
`cmu-logs-*` gom chẩn đoán CMU, TPMS và SpeedMap đang có, có lọc thông tin
riêng tư và giới hạn dung lượng. **HUỶ** chỉ thoát. Xem `LOG-STEPS.txt`.

**Phiên bản:** ghi trong `tpms/VERSION`, mỗi bản có tag `vx.y.z`. Trên xe xem ở
Settings > Thông tin. Hộp thoại cài hiện bản trên USB ở tiêu đề và bản đang cài
ở dòng trạng thái.

**Cảm biến hãng khác:** nhiều loại cảm biến BLE rẻ tự phát số liệu, không cần
bộ thu. Hiện có bộ giải mã TP630 (ZEEPIN), BR và VIETMAP BT10 (thử nghiệm, lấy từ
app VIETMAP Live, chưa có capture thật); áp suất BR là **ước lượng**, có dấu `~`.
Vào **Cài đặt → Thiết bị TPMS** để
xem các cảm biến xe đang nghe thấy, rồi chạm vào từng cái để chọn bánh.
Chọn **Tự động kết nối** để xóa lựa chọn và quay lại dò bộ thu.

**Quét và chọn bộ thu BLE** (nhánh thử nghiệm, Bluetooth tích hợp của xe).
Khi xe đỗ, vào **Cài đặt → Thiết bị TPMS → Bộ thu · 4 bánh → Quét thiết bị BLE**.
Khi thấy **Quét ngay**, xác nhận để tạm dừng số đo trong tối đa 2 phút.
Đối chiếu đuôi địa chỉ với app hãng, chọn bộ và giao thức rồi xác nhận.
Xe chuyển nguồn ngay trong phiên hiện tại. Kiểm tra số bánh đã nhận.
**Dừng quét**, Back ở danh sách hoặc hết giờ sẽ trả về cấu hình trước.
Nếu đang dùng chế độ tự động, xe có thể chọn bộ khác ở gần.
Với van BLE, vào **Cảm biến rời · 1 bánh**, chọn cảm biến rồi gán vị trí.
Sau khi gán bánh đầu, xe tiếp tục nghe các bánh khác.
Nếu radio chưa xác nhận hỗ trợ chuyển trực tiếp, màn hình sẽ đề nghị đặt lịch
quét cho lần khởi động sau. Làm theo lời nhắc khởi động lại nếu có.
Mục **Bộ đã lưu** cho đổi giao thức hoặc quên bộ. ICAR C340 vẫn cần thử phần cứng thật.
Xem [đặc tả và giới hạn](tpms/SPEC-BLE-RECEIVER-SELECTION.md).

**Bộ thu VIETMAP TW50** (thử nghiệm, 1.0.9): xe tự nối vào bộ thu tên
`Vietmap TPMS`, chỉ bật notify, không ghi lệnh hay cài đặt gì. Bộ thu thường
chỉ nhận một kết nối, nên khi xe đang nối thì app VIETMAP Live trên điện thoại
có thể không nối được, và ngược lại. Chưa thử với bộ thu thật. Xem
[VIETMAP.md](tpms/VIETMAP.md).

**1.0.13:** xe dùng TPMS kiểu phần mềm, đã gỡ TPMS (hoặc nạp lại firmware) rồi
cài lại từ MZD Store vẫn giữ kiểu phần mềm, không chuyển sang kiểu gắn bo mạch.
Sau khi nạp firmware mới, TPMS không bao giờ chép bds của firmware cũ trở lại.

**1.0.12:** cập nhật TPMS từ MZD Store không còn lỗi trên xe đang dùng TPMS
kiểu phần mềm (đọc cảm biến qua Bluetooth của xe): bản cập nhật giữ nguyên kiểu
đang cài.

**1.0.11:** sau khi khôi phục cài đặt gốc màn hình, hàng TPMS không còn mất
hẳn khỏi Applications: lúc khởi động TPMS tự gắn lại dòng nạp màn hình (hiện lại
ngay lần đó hoặc lần khởi động sau).

**1.0.10:** nếu xe nối nhầm vào một thiết bị không phải bộ thu (ví dụ TW50 chỉ
thấy qua FFE0, hay một thiết bị lạ ở bãi xe), xe ngắt ra, bỏ qua địa chỉ đó và
dò tiếp, thay vì tắt TPMS tới lần khởi động sau. Frame THACO không có số đo
(trạng thái "chưa nghe cảm biến", pin, ngưỡng) không còn làm áp suất cũ trông
như mới. Nhiệt độ TW50 ngoài −40..125 °C bị coi là không hợp lệ.

**An toàn:** mỗi lần nổ máy thư viện chỉ được nạp vào bds một lần. Nếu bds
khởi động lại trong cùng lần đó, phần còn lại chạy bds gốc nên xe không bị
bootloop; lần nổ máy sau tự thử lại. Mọi thay đổi đều có bản sao lưu và gỡ ra được. Không dùng MZD-AIO
với firmware này.
