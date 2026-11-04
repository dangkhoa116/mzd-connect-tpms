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
  `tpms-cmd.lua` saves settings and tyre rotation (loopback port 8766). The
  frame format is in `tpms/PROTOCOL.md`. `tpms/decoder.py` is the reference
  decoder, and its output defines the `data.json` schema.
- **`tpms/hmi/`**: the screen. It is ES5 for the car's Opera 12 and uses the
  HMI's own controls: List2 settings, the Ump3 button bar and the status-bar
  notification. It is loaded through `developer_mode_GuiConfig.js`, so no HMI
  file is edited.
- **`tpms/install/`**: install and rollback, for the touch screen or the
  terminal, and the kit builder.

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
names are TPMS's own (since 0.9.20): another kit unpacked onto the same stick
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
node tpms/hmi/test_prefs.js                               # saved settings win over a frozen browser storage
python tpms/tools/test_bts_splice.py
BUSYBOX=busybox.exe python tpms/tools/test-hci-probe.py   # busybox-w32
# in WSL:
BUSYBOX=none python3 tpms/install/test_kit_check.py       # kit corruption + touch/terminal refusal
BUSYBOX=none python3 tpms/install/test_install.py         # installer, fake CMU, failure injection
BUSYBOX=none python3 tpms/install/test_wrapper.py         # the bds wrapper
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

MIT, © 2026 Dang Khoa (dangkhoa116). Mazda, Mazda Connect and CX-5 are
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

**An toàn:** mỗi lần nổ máy thư viện chỉ được nạp vào bds một lần. Nếu bds
khởi động lại trong cùng lần đó, phần còn lại chạy bds gốc nên xe không bị
bootloop; lần nổ máy sau tự thử lại. Mọi thay đổi đều có bản sao lưu và gỡ ra được. Không dùng MZD-AIO
với firmware này.
