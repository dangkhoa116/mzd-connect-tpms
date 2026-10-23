# Handoff: nhánh `claude/ble-stable-relink`

Tình trạng ngày 23/10/2026. Đọc hết trước khi build hay cài lên xe.

## 1. Mục tiêu

Kết nối BLE giữa xe và bộ nhận TPMS ổn định hơn. Log các chuyến 18–20/10 cho thấy bộ nhận rớt trung bình khoảng 16 phút một lần, và mỗi lần mất 14 giây đến vài phút mới nối lại, có lần không nối lại được. Tính trên 8 chuyến, thời gian có dữ liệu là khoảng 94%.

## 2. Các commit trên nhánh (base: `main` @ `dbb870d`, TPMS 0.9.3)

| Commit | Nội dung |
|---|---|
| `0c6fb5c` | Supervision timeout 5 s lên 20 s. Sau khi rớt, nối thẳng vào địa chỉ đã biết; không được thì hủy (LE Create Connection Cancel) rồi dò lại. Stay mode không còn abort khi connect quá giờ, hoặc khi lệnh ngắt không có phản hồi. 6 vòng dò đầu cách nhau 5 s. Log `disconnect reason` kèm giải thích. |
| `7c6f0df` | Theo review Codex. **P1:** ai được nhận phản hồi HCI_Disconnect giờ theo một hàng đợi (của ta hay của bds) theo thứ tự lệnh gửi ra dây, không dựa vào `st`. **P2:** lệnh Cancel chờ đến khi không còn lệnh nào của bds chưa được trả lời. |
| `f179fd0` | Review P3: gói Disconnection Complete đến trước Command Status của lệnh ngắt thì dò lại ngay. |
| `8b5537a` | Thư viện cho xe build lại bằng **GCC 9.4 (Ubuntu 20.04)**. `run_tests.sh --arm` từ chối trình biên dịch khác GCC 9, trừ khi đặt `TPMS_ANY_ARMCC=1`. |

Tệp đã sửa: `tpms/v3/v3.c`, `tpms/v3/test_v3_unit.c`, `tpms/v3/run_tests.sh`, `tpms/v3/libtpms-v3.so`.

`libtpms-v3.so` trong commit `8b5537a` có sha256 bắt đầu bằng `7ad53300246df391`. Bản build lại sau khi sửa mục 8.2 và 8.5 (commit `ac4f1d6`, GCC 9.4) có sha256 bắt đầu bằng `6326cec47d1e64c4`.

Toolchain cho xe là GCC 9.4 ở mục 4, **không phải** `m3-toolchain` (GCC 4.9.1, của repo `mazda-carplay-hud`/`mzd-vietnav-hud`).

## 3. Kết quả trên xe

- **Bản build bằng GCC 13 (commit `f179fd0`):**
  - Lần khởi động 1 chạy tốt: kết nối ở giây 98. Ở giây 244 rớt với `disconnect reason 8` (supervision timeout: bộ nhận im lặng hơn 20 s). Xe nối thẳng vào địa chỉ cũ, 12 s không trả lời, hủy được, chuyển sang dò lại.
  - Lần khởi động 2: **bds đứng ở giây 30**, ngay sau phản hồi `ff26`, trước HCI_Reset. Watchdog tắt preload ở giây 163 (`no sign of life for 40 s at 5632 bytes`).
- Trong toàn bộ `wrapper.log` của xe chưa từng có lần watchdog tắt preload trước đó. Ở giây 30, code của ta chỉ chuyển dữ liệu qua, không có logic mới nào chạy. Vì vậy **nghi phạm là trình biên dịch (GCC 13)**, nhưng mới thấy 1 lần nên chưa chứng minh được.
- **Bản build bằng GCC 9.4 (commit `8b5537a`) chưa cài lên xe.**
- Đáng chú ý: dù đã tăng supervision lên 20 s, bộ nhận vẫn rớt với lý do 0x08 và không trả lời khi xe gọi lại. Cần kiểm tra **nguồn điện của bộ nhận** (có bị ngắt, có ngủ không) và chỗ đặt (RSSI chỉ khoảng −82 dBm).

## 4. Toolchain đúng cho bản chạy trên xe

Thư viện đang chạy trên xe được build bằng `arm-linux-gnueabi-gcc 9.4.0-1ubuntu1~20.04.2` với header glibc 2.31. Đã kiểm chứng: build `v3.c` của `main` bằng toolchain này ra tệp **giống hệt từng byte** với `libtpms-v3.so` của `main`.

**Nếu máy là Ubuntu 20.04, hoặc dùng Docker `ubuntu:20.04`:**

```sh
apt-get install gcc-arm-linux-gnueabi binutils-arm-linux-gnueabi qemu-user lua5.1
# arm-linux-gnueabi-gcc --version  ->  9.4.0-1ubuntu1~20.04.2
```

**Nếu là bản Linux khác:** lấy gói của Ubuntu 20.04 rồi giải nén vào một thư mục riêng, không cài vào hệ thống.

```sh
R=$HOME/focal-armel; mkdir -p $R/debs && cd $R/debs
B=http://archive.ubuntu.com/ubuntu
for u in \
  pool/universe/g/gcc-9-cross/gcc-9-arm-linux-gnueabi_9.4.0-1ubuntu1~20.04.2cross2_amd64.deb \
  pool/universe/g/gcc-9-cross/cpp-9-arm-linux-gnueabi_9.4.0-1ubuntu1~20.04.2cross2_amd64.deb \
  pool/universe/g/gcc-9-cross/gcc-9-arm-linux-gnueabi-base_9.4.0-1ubuntu1~20.04.2cross2_amd64.deb \
  pool/universe/g/gcc-9-cross/libgcc-9-dev-armel-cross_9.4.0-1ubuntu1~20.04.2cross2_all.deb \
  pool/universe/b/binutils/binutils-arm-linux-gnueabi_2.34-6ubuntu1.11_amd64.deb \
  pool/universe/c/cross-toolchain-base/libc6-dev-armel-cross_2.31-0ubuntu9.9cross1_all.deb \
  pool/universe/c/cross-toolchain-base/libc6-armel-cross_2.31-0ubuntu9.9cross1_all.deb \
  pool/universe/c/cross-toolchain-base/linux-libc-dev-armel-cross_5.4.0-110.124cross1_all.deb \
  pool/universe/g/gcc-10-cross/libgcc-s1-armel-cross_10.5.0-1ubuntu1~20.04cross1_all.deb \
  pool/main/i/isl/libisl22_0.22.1-1_amd64.deb \
  pool/main/m/mpfr4/libmpfr6_4.0.2-1_amd64.deb \
  pool/main/m/mpclib3/libmpc3_1.1.0-1_amd64.deb
do curl -fsSO "$B/$u"; done
mkdir -p $R/root && for d in *.deb; do dpkg-deb -x "$d" $R/root; done   # không có dpkg-deb: ar x + tar
mkdir -p $R/bin
cat > $R/bin/arm-linux-gnueabi-gcc <<EOF
#!/bin/sh
LD_LIBRARY_PATH=$R/root/usr/lib/x86_64-linux-gnu exec $R/root/usr/bin/arm-linux-gnueabi-gcc-9 -Wl,--sysroot=$R/root "\$@"
EOF
# -Wl,--sysroot: libc.so ghi đường dẫn tuyệt đối /usr/arm-linux-gnueabi/lib/...;
# thiếu nó thì trên máy chưa có thư mục đó, bước link báo "cannot find libc_nonshared.a".
# Kết quả build vẫn giống hệt từng byte (đã kiểm ở bước dưới).
chmod +x $R/bin/arm-linux-gnueabi-gcc
ln -sf $R/root/usr/bin/arm-linux-gnueabi-readelf $R/bin/arm-linux-gnueabi-readelf
```

**Kiểm tra toolchain trước khi dùng** (bắt buộc):

```sh
cd mzd-connect-tpms
git show main:tpms/v3/v3.c > /tmp/v3-main.c
$R/bin/arm-linux-gnueabi-gcc -shared -fPIC -O2 -Wall -Wextra -s -fno-stack-protector \
    -o /tmp/main-rebuilt.so /tmp/v3-main.c -ldl
git show main:tpms/v3/libtpms-v3.so | cmp - /tmp/main-rebuilt.so && echo BYTE-IDENTICAL
echo '#include <features.h>
__GLIBC__ __GLIBC_MINOR__' | $R/bin/arm-linux-gnueabi-gcc -E - | tail -1   # phải ra: 2 31
```

## 5. Build và test

```sh
cd tpms/v3
ARMCC=$R/bin/arm-linux-gnueabi-gcc sh run_tests.sh --arm
# Phải ra: 23 BTS / 311 unit / 99 integration / 311 unit ARM (qemu),
#   "car compiler: ... 9.4.0", "no libc symbol v1 did not already need",
#   "ALL TESTS PASS". Thư viện nằm ở /tmp/tpms-v3-build/libtpms-v3.so
sha256sum /tmp/tpms-v3-build/libtpms-v3.so   # từ ac4f1d6: 6326cec47d1e64c4 (8b5537a: 7ad53300246df391)
```

Ghi chú:
- `test_v3_unit` chạy qua qemu-arm có lúc báo `clock: time went backwards` (do qemu, đã chạy lại 3 lần đều qua).
- Phần daemon cần `lua5.1`. Thiếu thì bước đó bị bỏ qua.

## 6. Đóng bộ cài cho xe

`build-kit.py` cần hai thứ không có trong repo:
- `ble.bts` (gói service pack đã ghép; chứa code của Mazda, **không được** đưa vào repo),
- các tệp kích hoạt TouchTune.

Lấy cả hai từ bộ All-in-One cũ (`tpms-kit/ble.bts`, cùng `TOUCHTUNE.ID`, `jci-autoupdate`, `LAUNCHER.NAME`, `LICENSE`, `NOTICE` và tệp `$(...).up`).

```sh
TPMS_BLE_BTS=<AIO>/tpms-kit/ble.bts TPMS_TOUCHTUNE=<AIO> \
  python3 tpms/install/build-kit.py <thư mục ra hoặc gốc USB>
```

`build-kit.py` không chép các tệp phụ. Muốn bộ cài đủ như All-in-One thì chép thêm từ AIO: `TI128x-INIT-BLE.bts` và `libtpms-v3.so` ở gốc USB (để `tpms-v3.sh` dùng), `cmu-logs.sh`, `cmu-collect.sh`, `go.sh`, `dev.html`, `js/`, `css/`, `mp3/`, `mp3title.txt`, `CREDITS.txt`, `SOURCE.txt`, `VERSION`. Tệp `libtpms-v3.so` ở gốc phải là bản vừa build.

## 7. Cài lên xe và lấy log

- **Cài:** cắm USB, chọn TPMS, bấm **CAI DAT** (cài đè được, đồng thời xóa trạng thái `bds-off` và đặt lại `keep-logs` = 10). Xe tự khởi động lại.
- **Log (bộ 0.9.3):** cắm USB, chọn TPMS, bấm **HUY**. Log tự lưu vào `tpms-logs-1970…` (đồng hồ xe reset về 1970).
- **Log (bộ 0.9.4):** ở màn đầu bấm **Log**, chờ "Da luu log". Bấm HUY ở bộ này sẽ không lưu gì.
- **Tệp cần xem:**
  - `flash-v3.log` và `.prev`: các dòng `disconnect reason`, `connecting straight to the address it had`, `connect cancel sent`, `ABORT`.
  - `wrapper.log`: watchdog có tắt preload không.
  - `v3-watchdog.log`: bản chụp log lúc watchdog tắt preload.
  - `diag.txt`.
- **Tính % thời gian có dữ liệu:** dùng script đã dùng cho các trip cũ. Đếm từ dòng `# connected, handle` đầu tiên; mỗi khoảng từ `link to the box is down` (hoặc `dropping the link`) đến lần `connected` kế tiếp là thời gian mất dữ liệu. Mức của bản cũ để so sánh là 94,1%.

## 8. Việc còn mở

1. Cài bản GCC 9.4 lên xe, theo dõi watchdog và % thời gian có dữ liệu. Nếu bds lại đứng ở init thì nguyên nhân không phải trình biên dịch. Khi đó so code đoạn init/filter giữa `main` và nhánh này: `rx_complete` (đoạn `goto not_ours`), `disc_push` trong `tx_byte`, `.symver dlsym`.
2. ~~Bước ngắt link khi bộ nhận im lặng (`stall_leave`) vẫn gửi lệnh ngay, không kiểm tra lệnh của bds đang chờ.~~ **Đã sửa (`ac4f1d6`):** lệnh Disconnect của ta giờ chờ có chỗ trên dây (`room_on_wire`, trước đây là `cancel_may_go`) giống lệnh Cancel; chờ quá `CONN_TIMEOUT` thì abort. Nếu link tự đóng trong lúc chờ thì không gửi gì, dò lại ngay. Test: `test_drop_waits_for_room`.
3. Hàng đợi Disconnect: nếu controller làm mất phản hồi cho lệnh của bds thì mục của bds kẹt mãi ở đầu hàng (reviewer chấp nhận được).
4. Supervision 20 s: khi có log `disconnect reason` của nhiều chuyến, cân nhắc hạ xuống 10 s.
5. ~~Dòng log `Q 01 0d 20 ...` (LE Create Connection) in **địa chỉ của bộ nhận**.~~ **Đã sửa (`ac4f1d6`):** 3 byte phần thiết bị in thành `xx`, chỉ giữ phần vendor như dòng `D`. Test: `test_connect_hides_the_address`.
   - `libtpms-v3.so` trong repo đã build lại bằng GCC 9.4 với hai sửa này (sha256 `6326cec47d1e64c4…`). `run_tests.sh --arm`: 23 BTS / 311 unit / 99 integration / daemon / 311 unit ARM (qemu), ALL TESTS PASS. **Chưa cài lên xe.**
6. Nhánh chưa merge, chưa có PR. Code 0.9.4 (launcher v8, loader dạng khối) chỉ có trên máy bạn, chưa push. Khi gộp, chỉ cần lấy các thay đổi trong `tpms/v3/`.
