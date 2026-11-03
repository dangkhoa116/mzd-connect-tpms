# Bộ TPMS riêng mã hóa 1.0.6

Ngày: 2026-11-03. Chỉ TPMS, không kèm OfflineMap hay bộ cài app khác.
Không tăng phiên bản app: HMI/daemon/native/BLE vẫn là 1.0.6 đã chọn.

## Đầu vào và gói giao

- Source `multi-brand` tại `567740fa555e43aac00d31e3bacba1736ac7787c`.
- ZIP gốc `mzd-connect-tpms-1.0.6-multi-brand-usb.zip`, SHA-256
  `e14b66f667a24c645a616122c5dd0ed9779c6cfde2592abfd06b8f125bf15aa8`.
- ZIP giao sau khi thêm notice theo skill mới:
  `tpms/dist/mzd-connect-tpms-1.0.6-encrypted-notice-usb.zip`:
  **752735 byte**, SHA-256
  `05720f773ad5ce0256d3f114a25c147d18862ee3c23d754ace40422ab6f71c1e`.
- 24 file ngoài, 43 file trong payload; inner manifest 42 entry.
- Payload giải nén: 995823 byte. Loader yêu cầu tối thiểu 12288 KiB RAM
  khả dụng và kiểm chỗ trống tmpfs riêng. Đây là ngưỡng tính của loader,
  không phải số peak RAM đo trên xe.

AES-256-CBC, key/IV mới mỗi build; RSA/SHA-256 bao phủ header, IV và
ciphertext. Dùng khóa ký có sẵn ngoài repo/kit; không thay khóa, không có
khóa ký riêng trong ZIP. Không khóa MAC, không activation server, không xóa USB.
Vật liệu giải mã offline vẫn khôi phục được từ loader; file đã cài trên xe
là plaintext.

## Thay đổi đóng gói

- Dùng adapter mới `mzd-kit-locker-signed/tools/build-tpms-encrypted-kit.py`;
  generic builder có `--payload-infra` giữ file required trong signed stage.
- Trigger TouchTune, assets vendor và shared launcher giữ nguyên byte từ
  ZIP gốc. Hai file vendor CRLF không bị normalize, không nới validator.
- TPMS app source, installer, rollback, checker, native/BLE đều ở trong
  payload mã hóa. Các wrapper ngoài chỉ định tuyến; không có `tpms-kit/`,
  `.lua`, `.so`, `.bts` hay source HMI loose trên USB.
- 40 file stage giữ nguyên. Chỉ `tpms-precheck.sh` đổi nơi ghi báo cáo sang
  `tpms-records`; manifest được tạo lại cho stage cuối. Không bỏ qua checker.
- Thêm `AI-ANALYSIS-NOTICE.txt` đúng 1240 byte từ asset của skill, trước
  manifest/mã hóa/ký. SHA-256
  `9cf2b8394e10e36f4d2d07006fa24793ade402e1bf04b80d269e8002ac60bb68`.
  Notice nằm trong payload được xác thực, không làm dài README khách.
  Đây là yêu cầu tác giả, không phải cơ chế buộc agent khác tuân theo và
  không thay license/quyền của thành phần bên thứ ba.
- Loader kiểm chữ ký trên bản sao RAM trước giải mã, kiểm archive paths/types,
  RAM thực khả dụng, có khóa một phiên; dọn RAM sau thành công/lỗi/handled
  signal. Hard kill có thể để lại RAM/lock tới reboot.
- Ghi trực tiếp log và backup qua symlink vào
  `kits/tpms/.mzd-kit-records/tpms-*/` trước restart; không copy cả stage lên USB.
  Giữ `tpms-backup`, báo cáo precheck, log touch/install/rollback/loader.
  Log collector gốc ghi `cmu-logs-*` ngoài root USB theo scope hiện có; không
  tự gom toàn bộ records lồng bên trong. Giữ cả USB khi mang log về máy.
- Giữ nguyên entry cài/gỡ và mã restart 75; không đổi đường boot, HMI/feed
  hay nội dung lib/BTS. Native SHA-256
  `5590cb0df4f33286854dd4bac788387c93f922a386b4196cdd2c850fbacea2d4`;
  BLE SHA-256 `c80cbcc1b54d13aaf91a3b9ba94a4239b152bd21c3de82bab721d0803212a4c4`.

## Kiểm tra đã chạy tuần tự

| Nhóm | Kết quả |
|---|---|
| Generic loader, mặc định | 30/30 pass |
| Generic loader, encrypted USB stage | 35/35 pass |
| Generic loader, encrypted RAM stage | 38/38 pass |
| Gói giao nguyên bytes, fake-CMU chroot, BusyBox 1.19.2/OpenSSL 1.0.1u gốc qua QEMU | 35/35 pass |
| Audit artifact độc lập, bản có notice | 32/32 pass |

ARM integration chạy script của gói giao **không rewrite/re-sign payload**,
trong filesystem riêng có đầy đủ đường dẫn CMU. Chỉ tools/runtime được bọc
để chạy ARM qua QEMU; mount, reboot, dialog và native services đều là stub.
Host mount/reboot không có trong chroot. Kiểm guard xác nhận mount resolve
tới stub trước khi chạy installer. Không chạy QEMU chồng phép đo khác.

Đã kiểm HỦY ngoài/inner không đổi file xe, inner checker **42 ok, 0 changed,
0 missing, 0 unlisted, 0 invalid**, cài/cài lại/gỡ thật qua menu mã hóa, trả
75, backup/log/precheck sống sau cleanup, cài/gỡ giữ hook add-on khác và giữ
cfg TPMS. Có Log qua collector thật. Thử IV/ciphertext hỏng, truncated,
signature hỏng/thiếu, wrong AES, low tmp/USB/actual RAM, thiếu OpenSSL,
duplicate lock, entry traversal; không chạy payload khi xác minh thất bại.
Generic suite còn kiểm RSA key khác, argv/code lỗi, IV mới và unsafe inputs.

Audit độc lập xác minh RSA, giải mã rồi so toàn bộ stage với ledger/source,
manifest đủ, HMI/daemon đã cài trong fixture đúng byte gốc, trigger/vendor
ngoài giữ nguyên, mode shell/line endings, CRC ZIP, không source app/key ký
riêng loose. Không dùng test cấu trúc ZIP để thay kết quả cài/gỡ.
Notice sau giải mã khớp asset skill và entry manifest; đổi notice, mã hóa lại
nhưng dùng chữ ký cũ thì RSA verify fail. HMI đã cài được so SHA-256 với
ledger nguồn gốc; không chỉ kiểm chuỗi version. Generic suites giữ kết quả
của lần trước vì code loader không đổi khi thêm notice; ARM/artifact đã chạy
lại trên bytes ZIP mới.

## Bằng chứng và các lượt bị loại

Workspace bản notice:
`C:/Users/ADMIN/Documents/ChatGPT/Work/tpms-encrypted-notice-1.0.6/`.
Ledger `build-evidence.json`, `arm-integration.log`, `arm-integration.json`,
`delivery-audit.json`. Kết quả/log generic ba mode và lịch sử bản chưa có
notice ở `C:/Users/ADMIN/Documents/ChatGPT/Work/tpms-encrypted-1.0.6/`.
Source builder/test tại repo `mzd-kit-locker-signed`, nhánh
`feat/signed-unbound-kits`, commit
`17b73a3cd07d36c9969e424f4e418ecd6e646f11` đã push lên
`dangkhoa116/mzd-kit-locker`; báo cáo/source TPMS ở nhánh `multi-brand`.

Private WSL: `/home/linux/tpms-encrypted-106/`. Candidate a1 thiếu persist
rollback log nên không giao; candidate a2 là bytes đã kiểm. Các lượt fixture
đầu bị lỗi PATH của chroot, argv0 BusyBox và stub df nhận nhầm `/tmp/mnt` là
tmpfs; giữ log/fixture để đối chiếu, không tính các lượt đó là pass/fail TPMS.
Không chỉnh số liệu để cho qua. Lượt cũ a5 qua đủ 35 checks; bản notice mới
`notice-b1.zip` và `notice-fake-b1` chạy lại qua đủ 35 checks. ZIP cũ không
bị ghi đè; artifact GitHub dùng tên có `encrypted-notice` để phân biệt.

## Chưa xác minh

Chưa chạy parser updater trong firmware: integration bắt đầu ở shared USB
launcher như TouchTune gọi nó; trigger package giữ nguyên từ kit thường.
Chưa cài USB/CMU thật, chưa reboot vật lý, chưa chạy radio/native BLE thực,
chưa đo Opera RAM hoặc núm xoay cho lớp đóng gói này. Fake-CMU chroot không
phải xe. Không chép lên USB thật. Không di chuyển tag app 1.0.6 khỏi commit
source ban đầu chỉ vì thay lớp đóng gói.

## Phát hành trên GitHub

Đã upload ZIP và `.sha256` lên prerelease trong repo private:
[TPMS v1.0.6](https://github.com/dangkhoa116/mzd-connect-tpms/releases/tag/v1.0.6).
Release ID `432396269`, đã publish, không còn draft. Tải lại hai asset bằng
GitHub API và so SHA-256 với file local: khớp. Cần đăng nhập tài khoản có
quyền repo để tải. Không đưa signing key hoặc bản plaintext stage lên GitHub.

Bằng chứng upload/đọc lại: `github-published.json`, `github-verified.json`
trong workspace bản notice. Kết quả fake CMU/ARM không được dùng để tuyên bố
đã thử gói này trên xe.
