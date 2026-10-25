# Bộ giả lập TPMS — ESP32-C3 SuperMini

Firmware dùng **một board C3 SuperMini** để kiểm tra đường BLE thật từ board
đến Mazda đang cài **TPMS 0.9.14 multi-brand**. Không cần đấu dây hoặc bộ RF.
Đây là số liệu thử, không đo áp suất lốp. **Không dùng số liệu này để đánh giá
lốp xe.** ICAR/70mai ở đây dựa trên APK, chưa xác nhận bộ thu thật.

Bản **0.1.1** bổ sung đối chiếu IPA ICAR TPMS iOS 1.1: tiền tố nhận lốp
`FC 08 01`, byte 7 giả lập pin = 30. Giữ FFE4 theo APK Android; IPA iOS
đăng ký notify cho các characteristic được tìm thấy, không cố định FFE4.
Khung ICAR FL bình thường: `FC 08 01 01 00 17 1E 1E 00 E3`.

## 1. Nạp board bằng máy tính

1. Giải nén toàn bộ gói ZIP vào một thư mục.
2. Cắm board bằng cáp USB có truyền dữ liệu, xem cổng COM trong Device Manager.
3. Đóng Serial Monitor nếu đang mở. Trong PowerShell, vào thư mục vừa giải nén:

   `powershell -ExecutionPolicy Bypass -File .\upload.ps1 -Port COM3`

   Thay COM3 bằng cổng của board. Ngày 25/10/2026 đã xác nhận ESP32-C3 rev 0.4,
   flash 4 MB trên COM3, sao lưu flash và nạp bản 0.1.1 theo yêu cầu người dùng.
   Script dùng Arduino CLI có trên máy này; máy khác cần cài Arduino CLI và
   core `esp32:esp32` 3.3.2, rồi truyền `-Cli` nếu không nằm trong PATH.
   Lệnh nạp sẽ thay firmware đang có trên board; không xóa toàn bộ flash.
4. Nếu không kết nối để nạp: giữ **BOOT**, nhấn/thả **RESET**, thả BOOT; xem
   lại số COM rồi chạy lệnh nạp lại. Khi nạp xong nhấn RESET hoặc rút/cắm USB.

Chỉ nạp file ứng dụng riêng ở offset 0 sẽ không boot. Nếu dùng công cụ nạp
khác, có file `firmware/c3_tpms_simulator.ino.merged.bin` để ghi tại **0x0**;
file này gồm bootloader, partition table và ứng dụng cho **ESP32-C3, 4 MB**.

## 2. Chọn loại bộ thu giả lập

Mặc định lần đầu là **ICAR**. Cấp nguồn USB từ máy tính hoặc pin dự phòng;
không cần USB của Mazda đọc board. Không chờ kết nối Serial để bắt đầu phát BLE.

Giữ **BOOT khoảng 1 giây khi firmware đang chạy**, rồi thả để đổi chế độ:

**ICAR → THACO → 70mai → ICAR**. Board tự khởi động lại và lưu chế độ.
Không giữ BOOT trong lúc RESET, trừ khi muốn vào chế độ nạp.

LED xanh GPIO8 thường gặp trên SuperMini báo theo chu kỳ 2 giây:

| Nhịp chớp | Chế độ | Bluetooth |
|---|---|---|
| 1 | ICAR | `ICAR-C3-TEST`, service FFE0 / notify FFE4 |
| 2 | THACO | `CX5-C3-TEST`, service FFE0 / FFE1; chờ lệnh ASCII BLE |
| 3 | 70mai | Manufacturer data, không kết nối GATT |

Nếu biến thể board không có LED GPIO8, dùng lệnh Serial để xem/chọn chế độ.
Chế độ 70mai không có tên trong gói quảng bá, vì phải dành chỗ cho dữ liệu;
chọn **đúng MAC** in ở dòng STATUS. MAC là địa chỉ thật của board, giữ nguyên
qua các chế độ. Company ID `0x1234` là giá trị giả lập, không phải ID 70mai thật.

## 3. Thử THACO trên Mazda

1. Chuyển board sang THACO (2 nhịp).
2. Vào **TPMS → Cài đặt → Thiết bị TPMS → Bộ thu · 4 bánh → Dùng bộ thu THACO / ICAR**.
3. Mazda tự quét và kết nối. Log board phải có `CONNECT`, `CCCD notify=1`,
   `WRITE BLE accepted`, sau đó các dòng `TX`.
4. Trở lại màn hình TPMS và đối chiếu bảng số liệu ở phần 6.

Nếu Mazda đang kết nối hộp THACO thật, nó có thể tiếp tục dùng hộp thật thay
cho board. Thử từng nguồn riêng; chọn mục này **không ép chọn MAC của C3**.

## 4. Thử ICAR trên Mazda

1. Chuyển board sang ICAR (1 nhịp).
2. Chọn **Dùng bộ thu THACO / ICAR** như trên.
3. Log: `CONNECT` → `CCCD notify=1` → `TX fc08...`. ICAR không chờ/gửi `BLE`.
4. Nguồn trong trang Thiết bị TPMS phải hiện ICAR (thử nghiệm); về màn hình
   chính để đối chiếu số liệu bốn bánh.

## 5. Thử 70mai trên Mazda

1. Chuyển board sang 70mai (3 nhịp).
2. Vào **TPMS → Cài đặt → Thiết bị TPMS → Bộ thu · 4 bánh**.
3. Chờ thấy dòng **70mai + MAC của C3** và chọn nó; đây là một bộ thu cho
   bốn bánh, không gán từng bánh trong mục Cảm biến rời.
4. Về màn hình TPMS, đối chiếu bảng. Board chỉ phát quảng bá; không có CONNECT
   hay CCCD. Log phải có `AD manufacturer TEST` và STATUS `mode=70mai`.

Mazda chỉ nghe quảng bá khi không giữ kết nối THACO/ICAR. Khi đổi loại test,
khởi động lại hệ thống Mazda theo cách bình thường nếu nó còn giữ kết nối
hoặc địa chỉ từ lần trước. Board không điều khiển việc khởi động lại Mazda.

## 6. Số liệu phải thấy và bài kiểm tra

| Bánh | Áp suất bình thường | Nhiệt độ bình thường |
|---|---|---|
| Trước trái | 2,3 bar | 30°C |
| Trước phải | 2,4 bar | 31°C |
| Sau trái | 2,5 bar | 32°C |
| Sau phải | 2,6 bar | 33°C |

Đặt bản đồ bánh về mặc định nếu từng đảo vị trí trong TPMS. Các số này
cố định để kiểm tra đúng thứ tự bánh; không phải số đo hoặc dữ liệu ngẫu nhiên.

Mở Serial Monitor **115200**, gửi một dòng lệnh (newline):

Nếu dùng Arduino CLI trên máy này:

`C:\work\mazda\work\tools\arduino-cli.exe monitor -p COM3 -c baudrate=115200`

Thay COM3 theo cổng thực tế. Có thể dùng Serial Monitor của Arduino IDE để
gửi lệnh nếu terminal CLI không gửi dòng theo cách bạn muốn.

| Lệnh | Kết quả |
|---|---|
| `status` / `help` | Xem chế độ, MAC, kết nối, bộ đếm hoặc trợ giúp |
| `mode icar` / `mode thaco` / `mode 70mai` | Lưu chế độ và khởi động lại board |
| `normal` | Khôi phục bảng số liệu bình thường |
| `low` | Trước trái 1,4 bar; kiểm tra cảnh báo thấp áp |
| `hot` | Sau phải 90°C; kiểm tra cảnh báo nhiệt độ |
| `pause` | THACO/ICAR ngừng notify; 70mai ngừng quảng bá |
| `resume` | Phát tiếp |
| `drop` | Ngắt kết nối THACO/ICAR rồi quảng bá lại để thử tự nối lại |

Muốn thử cảnh báo, đặt ngưỡng thấp 1,8 bar và nhiệt độ 75°C trong TPMS.
Chờ vài giây sau lệnh. `hot` thay thế `low`, không cộng dồn. Đảo lốp, đơn vị
hiển thị và cấu hình cảnh báo có sẵn trên Mazda vẫn ảnh hưởng kết quả.

THACO/ICAR: `pause` đủ lâu có thể khiến Mazda ngắt kết nối và thử lại; `resume`
không ép phía Mazda kết nối tức thì. 70mai giữ dữ liệu cũ tới khoảng 600 giây,
vì đó là thời gian hết hạn hiện tại; tắt board 10 giây không phải test hết hạn.

## 7. Lưu bằng chứng

Ghi lại: chế độ, bốn áp suất/nhiệt độ, phản ứng với `low`/`hot`, thời gian
nhận lại sau `drop` hoặc tắt/bật board. Lưu log Serial từ lúc board bắt đầu
kết nối. Nếu lỗi, lấy thêm **Log** từ launcher USB Mazda và ghi rõ đang thử
board giả lập. Khi kết thúc, rút nguồn C3; chọn lại nguồn TPMS thật của xe.

## Build và kiểm thử đã làm

Arduino core ESP32 3.3.2, NimBLE-Arduino 2.3.7. Cấu hình:
`esp32:esp32:esp32c3:CDCOnBoot=cdc,FlashMode=dio,FlashFreq=40,FlashSize=4M`.

`test_packets.py` biên dịch chính header tạo gói của firmware bằng g++, rồi
cho daemon Lua thật đọc đủ ba chế độ và normal/low/hot: 36 đối chiếu bánh /
tình huống, checksum THACO từ capture thật và độ dài quảng bá 70mai 29 byte.
ICAR/70mai vẫn dùng cấu trúc suy ra từ APK và đối chiếu IPA; test decoder
cùng fixture không chứng minh cấu trúc đó khớp bộ thu thật.

**0.1.1 đã chạy trên board C3 thật** và qua 40 kiểm tra bằng Bluetooth của
máy tính: GATT/notify ICAR và THACO, chờ BLE của THACO, ba tình huống số liệu,
pause/resume, ngắt/kết nối lại; 70mai phát manufacturer data và MAC khớp,
đổi số liệu, pause/resume quảng bá. Dữ liệu BLE nhận thật được đưa qua daemon
Lua thật để đối chiếu. USB Serial và trạng thái firmware cũng đã đọc được.
Xem `HARDWARE-0.1.1.md`. **Chưa test đường BLE từ C3 tới CMU/Mazda**, chưa có
bộ thu ICAR/70mai thật để xác nhận tương thích. Board hiện để ICAR/NORMAL.

Nguồn API: tài liệu Arduino ESP32 USB CDC của Espressif và ví dụ NimBLE_Server
trong NimBLE-Arduino 2.3.7 đã cài trên máy. Không nâng cấp thư viện toàn cục.
