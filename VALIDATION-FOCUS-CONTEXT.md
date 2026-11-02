# TPMS — phục hồi focus sau CarPlay → Home

Ngày kiểm tra: 02/11/2026. Nhánh làm việc `multi-brand`, base
`de3371d98bc25c184984f1d1c548ef6246aac881` (1.0.5). Sửa focus được commit ở
`06d049c295707cdd0d0ae6449bf2a9ef7e0830d0`, sau đó đóng gói thành 1.0.6.
Không cài USB/xe trong công việc này.

Tham chiếu Overlay: `e04ccfacc2a85174289ab1cb9c31d53812aa9db9`,
`keysHome`, `showEl`, `renderX` và `tests/hmi/overlay_keys_context.py`.
Đối chiếu trực tiếp source và firmware hiện có; không lấy các hướng dẫn skill
hoặc handoff cũ làm bằng chứng hành vi runtime.

## Vấn đề và thay đổi

Ở source 1.0.5, nếu lần trả focus đầu trong `keysHome()` thất bại, một lần
chuyển context không nhất thiết phát lại sự kiện focus. Khi dữ liệu không
đổi và không có chạm/phím mới, iframe có thể tiếp tục giữ focus. Fixture cố ý
làm `HTMLElement.prototype.focus` ở trang cha thành hàm rỗng, chạy hết
callback deferred, rồi phục hồi nó và đổi context giả mà không phát focus mới.
Source cũ thất bại; đây chưa phải tái hiện toàn bộ lỗi trên xe.

- Giữ callback `back` trên đối tượng của từng frame Home/CarPlay.
- `mousedown` trả focus ngay, chặn default, rồi thử lại deferred; `mouseup`
  và `click` cũng trả ngay và thử lại deferred.
- `framesHome()` chạy đầu watcher 300 ms hiện có, đầu `renderNow()` và callback
  của frame chạy trước khi đổi display. Không thêm interval.
- Giữ điều kiện `document.activeElement === f`, một `focusHold` dùng lại và
  cách focus/blur span trong trang HMI. Không dùng `document.hasFocus()`.
- Không sửa đường chuyển tiếp keydown/keyup, `_btnHeld`, handler bên trong
  Multicontroller, WebSocket/XHR, font, CSS, vị trí/kích thước widget hoặc
  đường radio/daemon/installer. Không chuyển widget về trang cha.

SHA-256 `tpms/hmi/tpms.js` đã kiểm tra:
`553f70cade703523cdc0e5dde4007892755dc22bb350f4fe85f2e63c1df543cb`.
Đối chiếu diff: số `setInterval` vẫn 2; toàn bộ block data/feed byte-identical
với base khi đọc dưới dạng source LF.

Khi đóng gói 1.0.6, JS chỉ đổi chuỗi version so với `06d049c`; đã đối chiếu
byte sau khi thay ngược đúng chuỗi đó. Logic focus/feed và CSS giữ nguyên,
nên các kết quả GUI/Opera bên dưới là kiểm tra chính logic được đóng gói.
SHA-256 JS 1.0.6:
`0b5ce3245aa931e78a5cc9dc0fd54820299e5cc9c1cd2d2cd4af38d9bda76178`.

## Kiểm tra

`tpms/hmi/test_focus_context.py` chạy toàn bộ source trong Edge với clock và
WebSocket giả. Nó nạp nguyên stock `Multicontroller.js` từ firmware riêng
(`TPMS_MULTICONTROLLER`); không chép firmware vào repo. Test gọi qua DOM event,
không gọi trực tiếp handler Multicontroller và không tự xóa `_btnHeld`.

- Phục hồi cả Home/CarPlay khi lần đầu thất bại; không có dữ liệu/chạm mới.
- Chạm trả focus đồng bộ; render trả trước khi ẩn frame.
- Lặp chuyển context với Home bật/tắt, có/không có dữ liệu mới và frame bị ẩn
  khi đang giữ focus.
- Hai nửa phím 77, 78, 13, 8, 37–40, qua cả DOM event và keyboard của browser:
  stock callback nhận đúng một lần
  `cw, ccw, selectStart, select, goBack, leftStart, left, upStart, up,
  rightStart, right, downStart, down`; không còn held key. Kiểm cả
  `simulation`, `which`, `keyCode`, `shiftKey` của event chuyển tiếp.
- Frame add-on khác giữ được focus qua watcher và render.
- MutationObserver của fixture không thấy ghi DOM trang cha khi dữ liệu đổi
  bình thường sau khởi tạo. Nhiều lần phục hồi dùng lại cùng span, số span
  không tăng. Đây là kiểm DOM, không phải đo RAM dài hạn.

GUI suite `sim_check_frames.py all` gồm các đường frames, keys, native,
in-page fallback và fixture context. Nó dùng HMI thật do simulator phục vụ,
route file add-on/CSS trực tiếp từ working tree. Phần native kiểm chạm nút Home
mở màn hình lốp, nhấn núm mở Ump3 ngay, xoay, Back thu thanh nút và Back đóng
màn hình. Phần Move kiểm kéo trong frame, thả ra ngoài, Done lưu và Cancel.

### Kết quả

| Kiểm tra | Kết quả |
|---|---|
| Fixture focus Edge, source cũ `de3371d` | FAIL đúng bước watcher phải phục hồi Home, sau khi xác nhận fixture giữ focus |
| Fixture focus Edge, source sửa | 68/68, hai lượt |
| GUI: frames + keys + native + fallback Home/CarPlay | 107/107 mỗi lượt, hai lượt; không có page error |
| Opera ARM 12.10, source cũ | 18/22; FAIL đúng bốn bước phục hồi, các precondition đạt |
| Opera ARM 12.10, source sửa | 22/22 |
| Opera ARM 12.10, source sửa + Overlay `e04ccfa` | 22/22 |
| `node --check tpms/hmi/tpms.js` | PASS |
| Parse ES5 bằng Acorn đi kèm Node, `ecmaVersion:5` | PASS |
| `node tpms/hmi/test_feed_ws.js` | PASS |
| `node tpms/hmi/test_prefs.js` | PASS |
| `node tpms/hmi/test_receivers.js` | PASS |
| Builder/integrity với version 1.0.6, BusyBox/OpenSSL của CMU qua QEMU | 19/19; cài trên CMU giả, từ chối gói thiếu/sửa/CRLF và kiểm đường gỡ |
| `git diff --check` | PASS |

Lượt GUI 1: `sim_check_frames.py all` khi fixture focus ban đầu có 33 checks;
sau đó chạy bản fixture đầy đủ 68 checks và mode `native` 7 checks riêng.
Phần GUI của `all` có 100 checks, cộng native thành 107. Lượt GUI 2 chạy
`all` cuối cùng, gồm 68 focus +107 GUI. Hai lượt đều trên cùng source JS sửa
và không đổi source giữa các lượt. Không tính 33 checks ban đầu thêm vào 68.

Log/ảnh trên máy: `C:/Users/ADMIN/Documents/ChatGPT/Work/tpms-focus-recovery/`:
`gui-r1.log`, `gui-r1-context.log`, `gui-r1-native.log`, `gui-r2.log`,
`baseline-edge.log`, các thư mục `gui-r1/`, `gui-r2/` và `*-opera.json`.
Đã xem ảnh Home, Move và thanh nút native sau khi dùng núm. Frame có chữ/font,
nút Home vẫn mở màn hình lốp và kéo/lưu/Cancel hộp CarPlay qua cả hai lượt.

Build 1.0.6 dùng thư mục đầu ra sạch, đối chiếu đầu vào BTS/TouchTune với gói
1.0.4 trước đó và giữ nguyên library ARM SHA-256
`5590cb0df4f33286854dd4bac788387c93f922a386b4196cdd2c850fbacea2d4`;
không biên dịch lại library. `BUILD-INFO.txt` trong bộ cài ghi commit nguồn,
`SHA256SUMS.txt` ghi hash từng file và file `.zip.sha256` đi kèm ghi hash ZIP.
Log builder/integrity và bằng chứng build nằm ở
`C:/Users/ADMIN/Documents/ChatGPT/Work/tpms-release-1.0.6/`.

### Opera ARM

Chạy Opera 12.10 lấy nguyên từ firmware bằng qemu-arm, fixture riêng tại
`/home/linux/ohud-leak/tpms-focus-20261102`, namespace mạng riêng. Không sửa
lab/data của phép đo RAM đã hoàn tất. Mỗi probe ngắn 90 giây, có `fsz40`,
font Tipperary của xe và tiêm webfont vào frame như bộ giả lập hiện có.
Đây là test focus, không dùng RSS của probe ngắn để kết luận RAM.

Stock Multicontroller dùng trên Edge và ARM khớp byte, SHA-256
`5f0b33754e346a645faeced4b99cf3c6ba4ec1ebc89add09b09b915a9fe8095d`.
Probe nạp file trực tiếp từ firmware riêng; không chép vào repo. Dùng
`document.activeElement` và frame/DOM event, không gọi handler nội bộ.

Source cũ đã thất bại ở cả bốn bước: watcher phục hồi Home/CarPlay và phục hồi
hai frame bị ẩn. Probe giữ payload TPMS đứng yên; các nửa phím vẫn được
chuyển tiếp đúng, nên thiếu đường thử lại là một lỗi khác với chuyển tiếp
phím. Hai kiểm tra đếm sự kiện xác nhận không có thêm focus event sau khi
phục hồi prototype. Source sửa qua 22/22, gồm chính các bước phục hồi, callback stock đúng
một lần, không held key và không lấy focus của frame add-on khác. Lượt chạy
cùng Overlay tham chiếu cũng qua 22/22; chưa phải CarPlay video thật.
Raw của bộ probe cuối: `runs/old-a5`, `runs/fixed-a3`, `runs/overlay-a2` trong
fixture WSL, có `fixture.json`, `harness.py`, `probe.js`, beacon, log và ảnh.

Trong lúc xây probe có hai lỗi fixture: nạp Multicontroller trước stub `log`
nên không tạo được báo cáo, và lần focus lại một frame vừa ẩn/hiện không
thực sự giữ focus cho kiểm tra chuyển tiếp phím trên Presto. Đã sửa thứ tự
nạp; riêng ca chuyển phím focus body trong frame và xác nhận precondition.
Ca phục hồi vẫn dùng focus window của frame: focus body cho mọi ca làm
Presto thay đổi hành vi nhả focus khi ẩn, nên không dùng biến thể đó để
đánh giá regression. Bộ probe cuối giữ cùng fixture cho cũ/sửa/Overlay và
đếm cả sự kiện focus sau khi phục hồi prototype. Các lượt dựng fixture giữ
raw trong `runs/`, không tính là product pass/fail. Các lượt hợp lệ có ảnh và
beacon xác nhận font, đã xem ảnh Opera Home có chữ và ảnh chạy cùng Overlay.

## Cần thử trên xe

Chưa biết phiên bản hai add-on trên xe gặp lỗi; chưa thử xe hoặc CarPlay thật
trong công việc này. Ghi lại phiên bản TPMS/Overlay và làm các bước sau:

- [ ] Mở CarPlay, chạm/kéo hộp TPMS, dùng nút Home rồi xoay/chọn/Back ngay,
  không chạm vùng khác.
- [ ] Lặp khi widget Home bật và tắt, có/không có reading mới.
- [ ] Từ Home chạm nút widget mở màn hình lốp, dùng núm ngay.
- [ ] Lặp khi chạy cùng Overlay; kiểm cả khi một frame add-on khác giữ focus.
- [ ] Ghi có/không hồi phục khi chạm vùng ngoài widget nếu lỗi còn xảy ra.

Fixture chỉ mô phỏng lần trả focus đầu thất bại và context chuyển bằng stub.
Edge không chứng minh cơ chế focus của Opera; Opera ARM giả lập cũng không
chứng minh núm vật lý, video CarPlay thật hay mọi đường chuyển màn hình trên
CMU. Chưa đo RAM dài hạn cho bản sửa focus này và không dùng nó để tuyên bố
đã xử lý hiện tượng tăng RAM khi nạp cùng Overlay.
