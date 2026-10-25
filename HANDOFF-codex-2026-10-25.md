# Bàn giao cho Codex — 25/10/2026

## Cập nhật sau khi thực hiện — 25/10/2026

Phần dưới giữ lại bối cảnh bàn giao ban đầu; trạng thái mới là:

- Chủ xe xác nhận **TPMS 0.9.12 chạy tốt trên xe**. Không còn chờ xác nhận
  lỗi khởi động daemon của bản này.
- Mục 1: đã gộp sửa quyền boot hook, phục hồi khi đổi file thất bại và Last
  Mode vào Utils **0.3.5** local; 43 test đạt với BusyBox của xe qua QEMU.
  Có ZIP mới. Chưa push; GitHub chưa có phần sửa quyền của nhánh local.
- Mục 2: đã hoàn tất trước phiên này, có trên GitHub (`bd933a8`).
- Mục 3: launcher **v11** và collector giống từng byte ở TPMS, Utils và bộ
  cài VIETNAV chuẩn. Đã sửa builder VIETNAV để thật sự đóng gói collector.
  Menu thử BLE `native/usb` là luồng riêng nên được giữ nguyên.
- TPMS main đã lên **0.9.13**, có tag local và ZIP; xem
  `VALIDATION-0.9.13.md`. Bản mới chưa chạy trên xe.
- Mục 4: multi-brand đã nhận main 0.9.13, giữ các nguồn dữ liệu riêng và
  build lại .so từ source của chính nhánh bằng GCC 9.4. Đạt 356 unit check
  x64/ARM, 112 integration check và các test installer/collector/daemon/HMI.
- Mục 5: fixture integration chờ kết quả thực thay cho khoảng đợi cố định;
  báo đúng khi remount ro thất bại; connect/all kết nối sớm sau khi tắt scan
  được xác nhận. Scan-only vẫn giữ đủ cửa sổ. Regression mới hỏng 6 check
  trên source cũ và qua trên source mới.
- Đã xoá nhánh local `disc-queue-order`, `single-kit-text`. Giữ
  `ble-stable-relink` và remote của nó: upstream còn thiếu hai commit, Git
  từ chối xoá an toàn; không force-delete hay xoá remote trong phiên này.

Lưu ý kiểm thử: các integration binary dùng chung `/tmp/v3-*`; phải chạy
tuần tự dù `TPMS_WORK` khác nhau. Một lượt chạy đồng thời đã làm hai bộ test
can thiệp nhau; lượt tuần tự đầy đủ của cả hai nhánh đều đạt. Ba lượt lặp
integration main độc lập cũng đạt.

**Chưa push repo nào và chưa chép lên USB/xe.** Các bản mới chỉ được kiểm tra
trên PC/QEMU. Các hạng mục “chưa làm” dưới đây là lịch sử trước phiên này.

---

Chủ repo: dangkhoa116. Bối cảnh: add-on TPMS cho Mazda Connect (CMU150, firmware
74.00.331), cùng các add-on dùng chung USB và menu cảm ứng (Utils, VIETNAV HUD,
SpeedMap). Tài liệu này liệt kê các việc còn lại sau TPMS **0.9.12** (đã push,
`main` = `3932a8a`, tag `v0.9.12`).

Thứ tự ưu tiên: 1 → 2 → 3 → 4. Mục 5 là việc tồn đọng, làm khi rảnh.

---

## Bối cảnh bắt buộc phải biết

### Lỗi vừa tìm ra (lý do chính có tài liệu này)

**BusyBox 1.19.2 trên xe: `cp` chép đè lên một file đã có sẽ đổi quyền file
đích thành quyền của file nguồn.** BusyBox mới hơn và coreutils thì giữ quyền
của file đích, nên test trên PC/WSL không bao giờ bắt được lỗi này.

Đã kiểm chứng bằng chính busybox của firmware chạy qua qemu: `cp` một file 644
đè lên file 755 cho ra 644.

Hậu quả ngoài thực tế:
- Bộ cài `mzd-connect-utils` tạo `boot.new` (644) rồi `cp` đè lên
  `/jci/scripts/stage_wifi.sh`, nên file mất quyền thực thi.
- Service manager (`/jci/sm/sm.conf`, service `stage_wifi`) chạy thẳng file đó,
  nên **không dòng hook nào chạy**, kể cả của TPMS lẫn của Utils. Lỗi không báo
  gì: `smevents` vẫn ghi `SM_SVC_CMD_STARTED`.
- Gỡ Utils (`cp` lần nữa) không trả lại quyền.

TPMS 0.9.12 đã tự vệ, nên **không cần sửa thêm phía TPMS cho lỗi này**:
- Wrapper bds tự khởi động `tpms-boot.sh`.
- Bộ cài và rollback `chmod 755 stage_wifi.sh`.
- Precheck báo khi file mất quyền.
- `cmu-logs.sh` ghi `ls -l` các file hook.

### Các bẫy khác của xe đã gặp

- `tr` của BusyBox 1.19.2 không hiểu dải ký tự viết bằng mã bát phân:
  `'\40-\176'` xoá hết chữ và số. Viết `' -~'`. Đã sửa ở 0.9.9.
- USB bị gắn chỉ đọc. Phải `mount -o rw,remount "$USB"` trước lần ghi đầu tiên,
  kể cả một lệnh `>>`. Đã sửa ở 0.9.8.
- Remount `/` về ro có thể báo "busy" ngay sau khi thay một binary đang chạy.
  Khi đó không được in "read-only".

### Môi trường

- Windows + Git Bash + WSL `Ubuntu-24.04`. Repo ở `C:\work\mazda\work\repos\`
  (`/mnt/c/work/mazda/work/repos/` trong WSL).
- Python heredoc chạy qua Git Bash **làm mất dấu `\`**. Sửa file bằng công cụ
  edit, hoặc chạy script từ một file.
- Git chưa cấu hình danh tính. Dùng `git -c user.name=... -c user.email=...`
  cho từng commit, không sửa config.
- **Không push khi chủ repo chưa đồng ý.** Làm trên nhánh riêng, merge
  `--no-ff`, mỗi bản phát hành có tag `vX.Y.Z`.

**Chạy busybox thật của xe** (WSL). Rootfs giải nén mất symlink, nên phải chép
loader dưới đúng tên:
```sh
F=/mnt/c/work/mazda/work/firmware/rootfs; R=$HOME/carroot
mkdir -p $R/lib $R/bin
cp $F/lib/ld-2.11.1.so $R/lib/ld-linux.so.3
cp $F/lib/libc-2.11.1.so $R/lib/libc.so.6
cp $F/lib/libm-2.11.1.so $R/lib/libm.so.6
cp $F/bin/busybox $R/bin/
printf '#!/bin/sh\nexec qemu-arm -L $HOME/carroot $HOME/carroot/bin/busybox "$@"\n' > $HOME/carbb
chmod +x $HOME/carbb
# ví dụ: BUSYBOX=$HOME/carbb python3 tpms/install/test_wrapper.py
```
WSL dọn `/tmp` giữa các lần gọi, nên để file trong `$HOME`.

**Toolchain cho `libtpms-v3.so`:** GCC 9.4 / glibc 2.31 (Ubuntu 20.04 armel),
đã giải nén ở `~/focal-armel`; wrapper là `~/focal-armel/bin/arm-linux-gnueabi-gcc`.
```sh
cd tpms/v3 && ARMCC=$HOME/focal-armel/bin/arm-linux-gnueabi-gcc sh run_tests.sh --arm
cp /tmp/tpms-v3-build/libtpms-v3.so tpms/v3/libtpms-v3.so   # chỉ khi v3.c đổi
```
Khi đạt sẽ in `ALL TESTS PASS` (23 BTS, 328 unit, 99 integration, 328 unit qua
qemu-arm, kèm kiểm tra ký hiệu libc). Integration test **thỉnh thoảng hỏng
sẵn** (đã có từ trước 0.9.6, xem mục 5).

---

## 1. mzd-connect-utils: sửa lỗi `cp` làm hỏng quyền `stage_wifi.sh` (P1)

Repo: `C:\work\mazda\work\repos\mzd-connect-utils`.

⚠️ Repo đang ở nhánh `lastmode` với **20 file đã stage nhưng chưa
commit**, là việc dở của một phiên khác (Utils 0.3.0, `dist/mzd-utils-0.3.0-usb.zip`
được build từ đó). **Không reset, không stash đè.** Hỏi chủ repo trước, hoặc
làm trong một `git worktree` riêng từ `main` rồi để chủ repo quyết cách gộp.

Chỗ cần sửa:
- `install/utils-install.sh:120` `cp "$DIR/dev.new" "$DEV"` và
  `:122` `cp "$DIR/boot.new" "$BOOT"`.
- Trong `cleanup()` của `utils-install.sh`: `cp -p "$DIR/pre/stage_wifi.sh" "$BOOT"`.
  `pre/` được tạo bằng `cp -p` từ file đang có, nên nếu file đã 644 thì khôi
  phục vẫn ra 644.
- `install/utils-rollback.sh:27` `cp "$DIR/boot.off" "$BOOT"` và
  `:29` `cp "$DIR/dev.off" "$DEV"`.

Cách sửa:
- Ghi nội dung mà không thay inode/quyền: `cat "$DIR/boot.new" > "$BOOT"`,
  rồi `cmp` như hiện tại.
- Sau đó luôn `chmod 755 "$BOOT"` (quyền gốc của firmware), để lần cài hoặc gỡ
  Utils kế tiếp chữa luôn những xe đã bị hỏng.
- `developer_mode_GuiConfig.js` chỉ được trình duyệt đọc, quyền không quan
  trọng, nhưng dùng `cat >` cho nhất quán.

Test (`tests/test_install.py`):
- coreutils `cp` giữ quyền, nên test hiện tại không thể hỏng. Thêm **một** trong
  hai cách:
  - (a) kiểm tra tĩnh: không có lệnh `cp` nào ghi vào `$BOOT`;
  - (b) stub `cp` trong PATH giả mô phỏng BusyBox 1.19.2 (chép xong thì
    `chmod --reference=src dst`).
- Kiểm tra: `stage_wifi.sh` 755 trước khi cài vẫn 755 sau cài/gỡ; 644 trước
  khi cài thì thành 755 sau cài.
- Nếu được, chạy cả bộ test bằng `$HOME/carbb`.

Thêm vào `install/cmu-logs.sh` của Utils (bản copy của TPMS) phần `ls -l` như
TPMS 0.9.12, ngay trước `--- storage` trong `snapshot()`:
```sh
        echo "--- boot hook files (mode matters)"
        ls -l /jci/scripts/stage_wifi.sh /jci/bds/bds /jci/bds/bds.real /data_persist/tpms/tpms-boot.sh 2>/dev/null
```
Thêm cả `/data_persist/mzd-utils/service/utils-boot.sh` vào danh sách.

Tăng version Utils theo quy ước của repo (xem `addon.json`, `tools/build-kit.py`).

**Xong khi:** test của Utils đạt, có test chứng minh quyền 755 được giữ hoặc
được trả lại, và bộ cài trên xe (do chủ repo thử) chạy được `utils-boot.sh`
sau khi khởi động lại.

---

## 2. mzd-connect-emu: commit ghi chú skill

Repo: `C:\work\mazda\work\repos\mzd-connect-emu`.

- `skills/aio-compat/SKILL.md` đã thêm mục về bẫy `cp` của BusyBox 1.19.2,
  **chưa commit**. Commit nó.
- Thêm cùng nội dung (ngắn) vào `skills/mzd-car-scripts/SKILL.md`, phần quy tắc
  cho script chạy trên xe, kèm bẫy `tr` và USB chỉ đọc nếu chưa có.
- thư mục skills cục bộ của trợ lý (xem `~/.zcode` / cấu hình máy) là junction trỏ vào thư mục này, nên không cần chép.

---

## 3. Thống nhất menu USB dùng chung (`install-patches.sh`)

Menu (TouchTune trigger) được chép giữa các repo. Mỗi bản có dòng
`# mzd-touch-launcher: N`; `build-kit.py` chỉ thay menu trên USB bằng bản
**cùng số hoặc mới hơn**. Hiện trạng:

| Bản | Số | Ghi chú |
|---|---|---|
| TPMS `main` (`tpms/install/install-patches.sh`) | 9 | có remount rw trước Log (0.9.8) |
| TPMS nhánh `single-kit-text` (`d50144a`, chưa merge) | 9 | sửa chữ khi USB chỉ có một bộ cài: "CAI DAT = mo TPMS", tiêu đề "USB: TPMS"; `ask3` nhận tham số tiêu đề thứ 5 |
| Utils (`install/install-patches.sh`) | 10 | biết thêm nút UTILS, có remount rw |
| VIETNAV `installer/install-patches.sh` | 5 | **thiếu** remount rw trước Log |
| VIETNAV `native/usb/install-patches.sh` | (không thấy dòng số ở đầu file) | có remount rw |

Việc cần làm:
- Gộp tất cả thành **v11**: chữ khi chỉ có một bộ cài (từ `single-kit-text`) +
  nút UTILS (từ Utils v10) + remount rw trước Log.
- Chép đúng một bản đó vào cả ba repo.
- Chạy `test_cmu_logs.py` của từng repo. Test của TPMS cho USB giả ở chế độ chỉ
  đọc và có một test cho trường hợp chỉ có một bộ cài.
- Kiểm tra `cmu-logs.sh` của từng repo có `tr -cd '\11\12\15 -~'` (dải viết
  bằng ký tự thật) và phần `ls -l` ở mục 1.

TPMS: merge `single-kit-text` (đổi số thành 11), cập nhật
`TPMS-INSTALL-STEPS.txt` và README cho khớp, tăng TPMS lên 0.9.13.
Xoá nhánh `single-kit-text` sau khi merge.

---

## 4. TPMS: đưa `main` (0.9.7 → 0.9.12) sang nhánh `multi-brand`

`origin/multi-brand` (`30f07d7`, đang ở 0.9.6) chậm hơn `main` 13 commit. Cần
merge `main` vào `multi-brand`:

- `tpms/hmi/tpms.js`: `hookSystem()` có thêm hook `app._menuItemSelectCallback`
  (sửa lỗi với CASDK của AIO, 0.9.7). Các thay đổi riêng của multi-brand
  (LEARN/RECEIVERS, `natSelect`…) phải được giữ.
- `tpms/v3/v3.c`: `tx_settle()` (0.9.11). Sau khi merge, **build lại
  `libtpms-v3.so` từ `v3.c` của multi-brand** bằng GCC 9.4 rồi commit. Không
  lấy bản `.so` của `main`.
- `tpms/install/*`: wrapper "một lần thử mỗi lần nổ máy" (0.9.10), wrapper tự
  khởi động `tpms-boot.sh` và `chmod 755` (0.9.12), các bản sửa `cmu-logs.sh`
  (0.9.8, 0.9.9).
- Test: `run_tests.sh --arm`, `tpms/install/test_*.py` (`BUSYBOX=none`),
  `tpms/daemon/test_tpmsd.py` (cần `lupa`, có venv ở `~/.venv-tpms-tests`),
  `node tpms/hmi/test_receivers.js` (chỉ có trên multi-brand).
- Version của multi-brand đặt theo quy ước đã dùng (lần trước: cùng số với
  `main`).

---

## 5. Tồn đọng (ưu tiên thấp)

- **Integration test thỉnh thoảng hỏng** (`tpms/v3/test_v3.c`, chuỗi
  "plain-loop"): đôi khi đọc log quá sớm. Có từ trước 0.9.6, 5/6 lần hỏng khi
  đo trên `main` cũ. Cần một điểm đồng bộ thay cho việc chờ theo thời gian.
- **`tpms-install.sh` bước 4b** in "root fs back to read-only" ngay cả khi
  `mount -o remount,ro /` báo "busy". Kiểm tra kết quả lệnh, và nói đúng rằng
  root fs sẽ về read-only sau khi khởi động lại. Thêm test.
- **Kết nối sớm hơn khoảng 8 giây:** log xe ngày 24/10 cho thấy thư viện thấy bộ
  thu (`D MATCH`) ở giây 91,5 nhưng đợi hết lượt quét (giây 99,2) mới kết nối.
  Có thể dừng quét và kết nối ngay khi khớp. Phải giữ đúng các quy tắc
  trong `tpms/v3/README.md`, có unit test, và build lại bằng GCC 9.4.
- **Dọn nhánh đã merge:** nhánh máy `ble-stable-relink` và
  `disc-queue-order`. Nhánh `origin/ble-stable-relink` có 2 commit
  chưa có trên `main` (tài liệu bàn giao cũ); hỏi chủ repo trước khi xoá.

---

## Đang chờ ngoài thực tế (không phải việc của Codex)

Chủ repo sẽ cài TPMS 0.9.12 lên xe (đã từng cài Utils) rồi bấm **Log**. Kết
quả mong đợi:
- `tpms/live-boot.log` có dòng `tpms-boot start` (do wrapper khởi động);
- có `data.json`;
- `incident-before.txt` cho thấy `stage_wifi.sh` là `-rwxr-xr-x`.

Nếu vẫn không có số, gói log đó là điểm bắt đầu.

> Ghi chú 25-10 (phiên dọn dẹp): tên nhánh trong tài liệu này đã lược
> tiền tố để ngắn gọn; tên đầy đủ trên repo xem `git branch -a` (các
> nhánh làm việc tạm, xoá sau khi merge như mục 4).
