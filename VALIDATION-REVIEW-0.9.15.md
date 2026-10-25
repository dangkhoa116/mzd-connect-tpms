# Kết quả sửa review multi-brand — 26/10/2026

Nhánh làm việc ban đầu: `review/multi-brand-data-validity`, từ `639dc82`.
Commit sửa review `7694c6f` đã được push và merge bằng `--no-ff` vào
`multi-brand` tại `515adf5` theo yêu cầu chủ repo ngày 26/10/2026.
Chưa phải release mới; không merge main, không tạo tag, không đóng gói/copy
USB hoặc nạp lên xe/bo mạch.

## Đối chiếu từng mục

| Mục review | Kết quả |
|---|---|
| P0: thiếu bằng chứng phần cứng ICAR/70mai | Chưa giải quyết được bằng code. Giữ experimental, thêm JSON70mai experimental và checklist chưa tick trong cả hai tài liệu. Không tuyên bố tương thích J31/70mai thật. |
| P0: ICAR255/0C | Đã thêm guard hiển thị0..6.5bar/0..125C, không gọi255 là sentinel. Invalid làm null bánh đó, không cập nhật thời điểm valid và được xuất JSON ngay cả khi chưa có heartbeat. Giữ fallback0→byte7 vì có bằng chứng APK; IPA khác nên vẫn cần capture0C/âm. |
| P0: BR ước lượng | Đã thêm estimated/invalid, dấu~ và chú thích trên HMI. Offset mặc định14.5psi; file cấu hình riêng8..17psi cho dữ liệu BR tiếp theo, không thêm điều khiển HMI. Áp suất hiệu chỉnh âm thành null, không clamp0. |
| P1: nhận diện70mai còn yếu | Đã hiển thị company ID hex và nhãn thử nghiệm. Payload cả4bánh invalid không thể tạo connected=true. Chưa thêm company-ID allow-list vì chưa biết ID thật; chọn candidate không chứng minh hãng. |
| P1: selection/restart | Đã có thông báo khi chọn/clear, lời nhắc thường trực và pending_restart so với mode cấu hình lúc boot. Radio_mode không được trình bày là bằng chứng controller đã chạy. Callback chưa xác nhận không nói đã lưu. Active-scan vẫn là file setting, cần restart. |
| P1: stale600s | Đã kiểm tra lại cơ chế age/connected/seq và thêm age/stale từng cảm biến rời. Một bánh mới không thể khiến bánh cũ thành live. HMI làm mờ, ghi dữ liệu cũ, không báo lỗi hiện tại từ bánh stale. Giữ nguyên600s. |
| P1: pin MAC ICAR/THACO | Chọn phương án giới hạn minh bạch: đã ghi trên màn hình và docs rằng nối candidate đầu tiên. Chưa triển khai pin MAC; cần kiểm tra2receiver thật trước khi mở rộng đường radio ổn định. |
| P2: TP630 slot/BR scan/cache/fallback | Ghi slot chỉ là gợi ý, map thủ công giữ nguyên; UI nhắc quét chủ động; test sensors file hỏng vẫn đạt. Không thay đổi fallback HCI11/12. |

BR estimates/stale/invalid được giữ metadata trong snapshot RAM. Format
last-value cũ không có metadata: HMI không ghi các số đó như số đo chính xác
mới vào flash, kể cả khi đảo lốp. Chi tiết ở `tpms/BR.md`.

## File đã sửa/thêm

- Xử lý dữ liệu: `tpms/daemon/tpmsd.lua`, `tpms/decoder.py`.
- Trạng thái boot cấu hình: `tpms/install/tpms-bds-wrapper.sh`.
- HMI: `tpms/hmi/tpms.js`, `tpms/hmi/tpms.css`.
- Test: `tpms/daemon/test_tpmsd.py`, `test_icar.py`, `test_quality.py`,
  `test_quality_live.py`, `tpms/hmi/test_receivers.js`,
  `tpms/install/test_wrapper.py`.
- Docs: `README.md`, `tpms/ICAR.md`, `tpms/70MAI.md`, `tpms/BR.md`,
  `tpms/PROTOCOL.md`, báo cáo này.
- Không sửa `v3.c` hay thay thư viện ARM.

## Test — chạy tuần tự trên WSL Ubuntu24.04

| Lệnh/kiểm tra | Kết quả |
|---|---|
| python3 tpms/decoder.py | PASS sau khi sửa cả hai assertion BR thiếu estimated/invalid; test này bị bỏ sót trong lượt validation ban đầu |
| python tpms/daemon/test_tpmsd.py | PASS, all tests passed; gồm THACO, rotate/config, sensors,70mai và sensors file sai định dạng |
| python tpms/daemon/test_icar.py | PASS — 37 check |
| python tpms/daemon/test_discovery.py | PASS — 13 check |
| python tpms/daemon/test_quality.py | PASS — 19 check: metadata, offset, âm/invalid, company ID, pending và stale từng bánh |
| python tpms/daemon/test_quality_live.py | PASS — 2 check với FIFO thật: invalid ICAR xuất JSON không cần chờ heartbeat |
| node tpms/hmi/test_receivers.js; node --check tpms/hmi/tpms.js | PASS; quality flags, pending, notice, company ID, estimated và snapshot persistence |
| sh tpms/v3/run_tests.sh --arm | PASS toàn bộ: 384 unit x64/ARM, 130 integration, 23 BTS splice, daemon/FIFO và ABI gate |
| So binary ARM với bản đang commit | PASS, byte-identical, SHA2565590cb0df4f33286854dd4bac788387c93f922a386b4196cdd2c850fbacea2d4 |
| QEMU loader CMU glibc2.11 RTLD_NOW/open/read/dlclose | PASS |
| test_wrapper.py | PASS toàn bộ; thêm marker mode và xóa marker khi chạy stock |
| test_install.py | PASS toàn bộ, fake car với host sh |
| test_cmu_logs.py | PASS toàn bộ |
| CMU BusyBox 1.19.2 qua QEMU | PASS shell syntax và 7 case chọn nguồn/opt-in/marker khi disabled |
| Trình duyệt trên HMI Mazda thật trong simulator | PASS — 32 check qua 2 lượt liên tiếp, 0 page error; đã mở xem ảnh main stale/invalid/BR và Settings receiver/sensor |

Môi trường FIFO là Linux/tmp; không chạy integration song song. Log giữ đầy
đủ ở thư mục công việc, không chỉ tóm tắt. Bộ cài/wrapper được thử trên fake
car; không phải thử nghiệm Mazda thật. Các lỗi kiểm tra UI trong quá trình
sửa (chu kỳ poll, metadata estimate rơi ở learnRows, chữ bị cắt) đã được
dùng để sửa test/code/bố cục; không tính lượt lỗi là pass.

Các mục phần cứng vẫn cần receiver thật, radio capture, so4bánh với app/gauge,
phone đồng thời,2receiver và CMU. Không đưa ra phần trăm thành công từ test
synthetic, không tự điền company ID, sentinel hay lệnh activation.

## Kiểm tra handoff sau merge — 26/10/2026

`REVIEW-7694c6f.md` chỉ ra self-test decoder còn kỳ vọng dict BR cũ.
Đã tái hiện AssertionError ở assertion đầu; kiểm tra thêm thấy assertion BR
thứ hai cũng thiếu hai trường metadata. Sửa cả hai expected dict, không đổi
decoder runtime, giao thức, thư viện ARM hoặc HMI. Self-test đã đạt sau sửa.
Đã chạy lại theo thứ tự: decoder self-test, test_tpmsd.py, test_icar.py
(37), test_discovery.py (13), test_quality.py (19), test_quality_live.py
(2 FIFO), test_wrapper.py với BusyBox xe qua QEMU, test_receivers.js và
node --check tpms.js: tất cả PASS. Không build lại ARM; hash vẫn trùng bản
đã kiểm tra ở trên.

Phần sửa handoff chỉ cập nhật self-test và tài liệu, không đổi runtime;
giữ version 0.9.15, không tạo tag/release hoặc đóng gói lại USB.
