# TPMS dùng chung USB và bộ cài mã hóa

Kiểm tra ngày 2026-11-03: TPMS 1.0.6, nhánh `multi-brand`, commit
`567740fa555e43aac00d31e3bacba1736ac7787c`.

## Có dùng chung với bộ khác được không?

**Có, qua launcher chung và các entry riêng.** Launcher TPMS v11 hiện tìm
các file sau ở cùng thư mục với nó:

| File | Mục trong menu hiện tại |
|---|---|
| `tpms-touch.sh` | TPMS |
| `wcp-touch.sh` | CARPLAY |
| `vietnav-touch.sh` | VIETNAV |
| `utils-touch.sh` | UTILS |
| `other-touch.sh` | SpeedMap |

Đây là khả năng định tuyến menu; không phải chứng nhận mọi phiên bản các
app chạy chung ổn định trên xe. Sau khi TPMS trả mã 75 để restart, launcher
kết thúc phiên, không cho cài tiếp app khác trong lúc khởi động lại.

Không giải nén hai ZIP rồi chọn Replace All. Chúng có thể trùng launcher,
trigger, `SHA256SUMS.txt`, `BUILD-INFO.txt`, tên wrapper và assets. Builder
TPMS có logic giữ launcher mới hơn, giữ trigger đã có và chuyển launcher
payload cũ sang entry riêng khi nhận diện được; không tự xử lý mọi xung đột
của mọi kit. Manifest TPMS phải mô tả đúng bytes cuối cùng sau khi ghép.

`offlinemap-touch.sh` chưa được launcher v11 nhận diện. Muốn menu có nhãn
**OfflineMap** cần thêm routing thật hoặc adapter và test; không chỉ đổi tên
hiển thị, không chiếm `other-touch.sh` của bộ đang có.

## Bộ thường và bộ mã hóa

ZIP TPMS 1.0.6 hiện tại là **bộ thường có checksum**, chưa mã hóa hay ký số.
Checksum phát hiện thiếu/sửa file; người sửa cả file và manifest có thể vượt
qua. Bộ mã hóa dùng lớp loader riêng: xác minh chữ ký rồi giải mã payload
đã chọn vào RAM, chạy installer hiện có và dọn stage khi xong.

Thiết kế bộ chung OfflineMap + TPMS:

```text
USB/
  README.txt
  <một bộ trigger và menu chung đã xác minh>
  offlinemap-touch.sh           # wrapper định tuyến
  tpms-touch.sh                 # wrapper định tuyến
  kits/
    offlinemap/
      mzd-kit-run.sh
      offlinemap-touch.sh       # wrapper do builder sinh, nếu chọn tên này
      offlinemap-payload.enc
      offlinemap-payload.sig
    tpms/
      mzd-kit-run.sh
      tpms-touch.sh
      tpms-payload.enc
      tpms-payload.sig
```

Sơ đồ là hợp đồng thiết kế, **chưa phải ZIP chung đã build/test**. Mỗi
`mzd-kit-run.sh` chỉ mở payload của chính nó. Không chép hai output builder
đè root vì loader và metadata trùng tên. Wrapper ngoài tính đường dẫn theo
vị trí của chính mình và chuyển nguyên argv/mã thoát; không chứa installer.

## Recipe build để dùng lại

**Standalone TPMS đã có adapter:**
`mzd-kit-locker-signed/tools/build-tpms-encrypted-kit.py`, hướng dẫn tại
`docs/TPMS-ENCRYPTED.md` cùng repo. Adapter tách trigger/vendor nguyên bytes,
giữ required infra trong signed stage, tạo lại manifest và chuyển precheck
vào records bền vững. Dùng CLI hiện tại với source ZIP/hash đã chọn, khóa ký
có sẵn, output mới và báo cáo ngoài ZIP. Không phải công cụ tự ghép hai app;
các bước routing/cross-app bên dưới vẫn áp dụng khi làm bộ chung.

Adapter hiện thêm `AI-ANALYSIS-NOTICE.txt` từ asset được chọn trước khi tạo
manifest và ký; bản standalone 1.0.6 có notice đã qua 35/35 checks ARM và
32/32 audit artifact. Notice ở trong payload, không thay license bên thứ ba
và không phải cơ chế ép agent khác dừng. Xem `VALIDATION-ENCRYPTED-KIT-1.0.6.md`
ở gốc repo để biết đúng artifact/hash và giới hạn kiểm tra.

1. Chốt app, revision, version, source kit, trigger route của xe. Lưu input
   hash và thay đổi đóng gói vào báo cáo ngoài ZIP. Không lấy ZIP cũ chỉ vì
   có sẵn. Dùng thư mục output mới, giữ nguyên kit/backup trên USB người dùng.
2. Chọn **một** điểm vào được xác minh: root USB autorun có sẵn hoặc trigger
   TouchTune phù hợp. Bộ cài không root xe. Marker `jci-autoupdate` hay một
   file `tweaks.sh` riêng lẻ không chứng minh xe sẽ chạy nó.
3. Build source kit đầy đủ bằng builder của từng app. Với TPMS, giữ nguyên
   lib native, BLE BTS, HMI, installer/rollback và checker; kiểm VERSION/UI,
   BUILD-INFO, manifest trước khi chuẩn bị lớp mã hóa. Nếu không đổi native
   thì giữ bytes đã duyệt; nếu build lại phải qua loader gate riêng của repo.
4. Chuẩn bị staging profile có chủ đích: shared infra ở ngoài; toàn bộ file
   app/checker cần đối chiếu ở trong archive ký. Viết manifest cho stage cuối
   và giữ bảng đối chiếu với kit gốc; giải quyết các vướng mắc bên dưới trước.
5. Đọc CLI builder ký tại thời điểm chạy. Tham chiếu workspace:
   `C:/work/mazda/work/repos/mzd-kit-locker-signed/tools/build-signed-kit.py`.
   Dùng `--encrypt --ram-stage`, `--kit-name` riêng, entry whitelist riêng,
   output riêng. `--persist-dir`/`--persist-file` chỉ dành cho output thực sự
   cần giữ và không xung đột với file trong manifest. Không mặc định đóng cả
   bản đồ lớn vào RAM. Chưa có lệnh một bước hợp lệ bọc nguyên ZIP TPMS hiện
   tại; không dùng các cờ này để bỏ qua bước chuẩn bị stage.
6. Dùng khóa ký hiện có nằm ngoài repo/ZIP, không tạo đè hay in nội dung.
   Builder dùng AES-256-CBC với key/IV mới mỗi payload/build; RSA/SHA-256 ký
   header, IV và ciphertext. Loader kiểm chữ ký trên bản sao RAM trước giải
   mã, preflight archive/đường dẫn trước thực thi. Baseline crypto là OpenSSL
   1.0.1u gốc CMU; không tự đổi cipher/KDF theo toolchain mới.
7. Ghép menu/wrapper ngoài và hai thư mục encrypted riêng. Chỉ giải mã app
   được chọn vào stage `/tmp` mới, hạn chế quyền; giữ child đồng bộ hoặc chờ
   nó xong rồi mới dọn. Không lấy file USB chưa xác thực chèn vào stage tin cậy.
8. Lưu log/backup cần thiết trước khi installer có thể reboot. TPMS dùng
   `/data_persist/tpms-backup` và bản USB `tpms-backup`; các log có tên cố định
   và precheck có tên động. Chỉ khai báo persist vài file không tự bảo đảm giữ
   mọi collector. Không copy cả stage plaintext ra USB để cứu log.
9. Kiểm layout, bytes đã giải mã, inner checker, fake-CMU và CRC ZIP theo
   bảng dưới. Sau đó mới ghi trạng thái đã build, vị trí ZIP và SHA-256.

Vật liệu giải mã offline nằm trong loader có thể bị khôi phục. File sau cài
trên CMU vẫn là plaintext; lớp này không bảo đảm giấu mã tuyệt đối hay chống
người có quyền thay loader/public key. Không tự thêm MAC binding, activation
server hay xóa USB.

## Vướng mắc đã xác nhận ở đầu vào 1.0.6

Kiểm read-only bằng `members()` của builder ký, SHA-256 builder
`c12c54b9eb5ef59dd0a941d791d001ae25fa6c576c6fab4d6fbff25ff9fca915`:

| Vướng mắc | Cần xử lý khi triển khai |
|---|---|
| Tên `.up` TouchTune có ký tự shell bị validator từ chối trước tách infra | Tách trigger đã xác minh qua cơ chế riêng; coi tên là dữ liệu, không thực thi hoặc nới validator toàn archive |
| `css/init.css`, `js/run.js` vendor có CRLF nguyên gốc | Phân loại assets launcher và giữ hash/bytes; nếu đổi phải ghi rõ, test lại và tái tạo manifest; app shell vẫn LF |
| Generic builder đưa `install-patches.sh` ra infra; checker TPMS bắt buộc nó | Đóng bản cần kiểm vào archive ký hoặc triển khai staging profile được test; không tắt checker |
| Manifest gốc còn kê `LAUNCHER.NAME`, `TOUCHTUNE.ID`, `cmu-logs.sh`, `jci-autoupdate` | Chốt file nào ở trusted stage rồi tạo manifest tương ứng; không sao chép infra USB chưa ký vào stage |
| Hai output cùng tên `mzd-kit-run.sh` | Giữ riêng `kits/<app>/`, sửa routing ngoài và kiểm entry đúng |
| Launcher v11 chưa có mục tên OfflineMap | Bổ sung route/nhãn với kiểm tra; giữ nguyên các tuyến khác |

Bảng này ghi checkpoint dùng generic trực tiếp trước khi có adapter.
Adapter standalone mới giải quyết việc tách trigger, vendor CRLF và staged
manifest; generic có thêm `--payload-infra` để giữ known infra trong archive.
Sau khi builder đổi, kiểm lại thay vì coi các vướng mắc luôn tồn tại.

## Tiêu chí nghiệm thu bộ chung

| Kiểm tra | Kết quả cần đạt |
|---|---|
| Trigger → menu → app | Đúng entry; HỦY không cài; launch trùng không chạy hai installer |
| Chữ ký/giải mã | Sửa ciphertext/IV, sai key, thiếu/sai chữ ký dừng trước payload; không chạy dữ liệu chưa xác minh |
| TPMS stage cuối | Inner manifest/checker pass; lib/BTS/HMI đủ, đúng bytes và mode; không dùng `--no-kit-check` |
| Cài/gỡ thực | Fake CMU chạy entry thật, stub mount/reboot/dialog/native và chặn ghi ngoài fixture |
| Cùng xe | Cài A → B → gỡ A và B → A → gỡ B; app còn lại giữ file, hook, cấu hình |
| Restart | Mã 75 truyền tới launcher và kết thúc phiên, không mở app thứ hai |
| RAM/storage | Thiếu RAM/chỗ trống/dependency từ chối; stage dọn sau thành công/lỗi/handled signal |
| Log/backup | Còn sau khi stage bị xóa hoặc reboot; không mang plaintext stage lên USB |
| Gói giao | CRC/layout/modes hợp lệ; chỉ infra cần thiết ở ngoài, không source app hay khóa ký riêng |

RAM tạm lúc cài và Opera RSS khi các app chạy là hai phép kiểm khác nhau.
Test host/QEMU không xác nhận tương thích phần cứng, núm thật hoặc ổn định RAM
trên xe. Không chạy QEMU chồng phép đo Opera đang có.

## Bằng chứng lần viết tài liệu này

- ZIP thường 1.0.6: 748626 byte, SHA-256
  `e14b66f667a24c645a616122c5dd0ed9779c6cfde2592abfd06b8f125bf15aa8`.
- CRC pass; 53/53 entry manifest khớp khi đọc lại ZIP.
- `members()` từ chối tên trigger `.up`; kiểm trực tiếp cũng xác nhận hai
  vendor CRLF và các file bị tách infra. Không gọi signing/decryption, không
  đọc khóa riêng, không chạy trigger/installer hay tác động USB thật.
- Đây là kiểm source và định dạng đầu vào, chưa phải test cài chung hai app.
  Script/audit ở `C:/Users/ADMIN/Documents/ChatGPT/Work/tpms-kit-docs/`.

Skill tái sử dụng: `mzd-encrypted-usb-kit`, cài tại
`C:/Users/ADMIN/.codex/skills/mzd-encrypted-usb-kit/SKILL.md`.
Khi chỉ yêu cầu tài liệu, không tự build/publish; khi được yêu cầu build,
thực hiện recipe và báo rõ từng kiểm tra đạt/chưa đạt.
