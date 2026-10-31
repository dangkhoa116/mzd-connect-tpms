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
  Set `TPMS_TOUCHTUNE` to the folder that holds them.

## Tests

```
python tpms/decoder.py                                    # decoder self-test
python tpms/daemon/test_tpmsd.py                          # tpmsd.lua under Lua 5.1 (pip install lupa)
node tpms/hmi/test_prefs.js                               # saved settings win over a frozen browser storage
python tpms/tools/test_bts_splice.py
BUSYBOX=busybox.exe python tpms/tools/test-hci-probe.py   # busybox-w32
# in WSL:
BUSYBOX=none python3 tpms/install/test_install.py         # installer, fake CMU, failure injection
BUSYBOX=none python3 tpms/install/test_wrapper.py         # the bds wrapper
python3 tpms/install/test_cmu_logs.py                     # shared Log menu/collector, fake CMU
sh tpms/v3/run_tests.sh --arm                             # library unit + end-to-end, ARM build gate
ASH="busybox sh" sh tpms/v3/dry_run.sh                    # as root: tpms-v3.sh against a fake CMU
```

Do not run `test_install.py` under a full Linux BusyBox. Its own `mount`
applet ignores the stub and remounts your root read-only. Use `BUSYBOX=none`.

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
