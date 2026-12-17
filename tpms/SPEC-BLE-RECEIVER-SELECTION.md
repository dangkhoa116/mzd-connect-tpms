# Quét BLE và chọn bộ thu TPMS trên Mazda Connect

**Trạng thái** — Đã triển khai thử nghiệm trên nhánh `feature/ble-receiver-selection`, chưa phát hành, chưa thử xe. Mốc đối chiếu là `multi-brand` 1.0.13, commit `16ce48d`. Phạm vi là Bluetooth tích hợp của Mazda, `route=sw`.

## Quét ngay trong phiên hiện tại

Khi thư viện Bluetooth xác nhận sẵn sàng, HMI cho **Quét ngay** trong cả **Bộ thu · 4 bánh** và **Cảm biến rời · 1 bánh**. HMI không khởi động lại `bds`. Chỉ liên kết TPMS đang quản lý được yêu cầu ngắt. Số đo tạm dừng trong lúc tìm thiết bị. Chỉ thao tác khi xe đỗ.

1. Xác nhận để bắt đầu. Nếu kết nối cũ đang mở, chờ bộ điều khiển xác nhận đã ngắt. Nếu kết nối đang được thiết lập, yêu cầu hủy và xử lý cả trường hợp bộ thu vẫn kết nối thành công ngay lúc hủy.
2. Đối chiếu tên và đuôi địa chỉ. Với bộ thu dùng GATT, chọn đúng dòng rồi chọn giao thức. Với 70mai, vào danh sách bộ thu. Với van BLE đã nhận diện, vào danh sách cảm biến, chọn đúng mã và gán bánh. Sau khi gán bánh đầu tiên, radio tiếp tục quét.
3. Khi xác nhận đổi nguồn, chờ trạng thái và kiểm tra từng bánh. Chỉ xác nhận lưu cấu hình chưa chứng minh đã nhận dữ liệu.
4. **Dừng quét**, Back từ danh sách hoặc đóng cài đặt sẽ yêu cầu trở về cấu hình cũ. Sau 120 giây, thư viện tự yêu cầu khôi phục ngay cả khi HMI đã mất. Thời gian ngắt, kết nối lại và chờ gói tiếp theo phụ thuộc radio. Chế độ tự động có thể chọn một bộ khác. Nếu đã ghim địa chỉ, xe vẫn chỉ tìm bộ đó.

### Điều khiển và cách ly dữ liệu

- Wrapper chỉ bật đường điều khiển với `route=sw` trong chế độ chạy liên tục. Không mở UART thứ hai. Lúc boot xóa lệnh và xác nhận cũ. Nguồn 70mai và bộ cảm biến rời đã gán dùng chế độ chỉ quét.
- `POST /ble/scan-now` dùng `rev` và `enable=1|0`. Mở/hủy quét chỉ thay file trong RAM. Các lệnh đổi nguồn chuẩn bị lệnh tạm, lưu và kiểm tra cấu hình trước khi công bố lệnh bằng rename. Không chấp nhận lệnh HCI tùy ý.
- Thư viện đọc tối đa 36 byte từ `/tmp/tpms/ble-control` mỗi 500 ms khi vòng điều khiển chạy. Một dòng gồm 16 ký tự hex, dấu cách, chế độ và LF. Các chế độ là `a` tự động, `s` cảm biến, `m` 70mai hoặc địa chỉ ghim theo định dạng wrapper. Tiền tố `d` yêu cầu quét tạm và lưu chế độ cần khôi phục. Chỉ chuyển sau khi đã xử lý thao tác còn chờ. Nếu controller từ chối active scan với mã 0x11/0x12, các lần sau dùng passive trong boot đó.
- FIFO dùng `R <id> live|back|off` cho xác nhận lặp lại và `X <id> live|back <dòng>` cho dữ liệu. Mã `back` tách phiên sau timeout khỏi lúc đang quét. Daemon loại thông điệp sai phiên kể cả khi mất ACK. Mỗi kết nối GATT vẫn có epoch riêng. Bảng quét gắn với phiên và mã lệnh. Không dùng xác nhận `ble-live` quá 15 giây để bắt đầu quét ngay.
- Trong feed, `ble.runtime` báo khả năng chuyển trực tiếp, `ble.temporary` báo quét tạm, `ble.switching` báo còn chờ chuyển. `ble.generation` giúp HMI xóa số đo của phiên cũ. `active` và `radio_mode` theo chế độ đã xác nhận. Nếu thư viện dừng vì lỗi controller hoặc nạp bản vá thoại, không cố khởi động lại Bluetooth. Sai giao thức GATT có thể chọn lại sau khi liên kết đã đóng an toàn.

### Đối chiếu với bộ VIETMAP do chủ xe gửi

Đọc tĩnh `mzd_map_hud_full.zip`, không chạy bộ cài. Trong `vietmap-ble-radio/early.sh`, H50 khởi động mux trước `bds`, tách UART `/dev/ttymxc3` ra hai đầu `ttyBDS` và `ttyLE`. `run.sh` kiểm tra trạng thái mux và quyền dùng LE. Các chuỗi `ADVERTISING`, `VIETMAP_HUD_H50`, `TX_NOTIFY`, `WAIT_LE` trong `vietmap-h50` phù hợp với vai trò thiết bị ngoại vi chờ điện thoại kết nối. Đây là suy luận từ script và binary, chưa quan sát trên radio. TPMS cần chủ động quét và kết nối hoặc nghe quảng bá. Chưa kiểm thử hai cơ chế cùng quản lý Bluetooth. Không cài chồng mux này với preload TPMS.

### Đường dự phòng khi thiếu xác nhận trực tiếp

Khi có marker của wrapper nhưng chưa có xác nhận chuyển trực tiếp, giao diện có thể đặt lịch quét lúc khởi động như thiết kế ban đầu. Các quy tắc về lịch, phiên quét cả boot và thông báo khởi động lại dưới đây mô tả đường dự phòng. Nếu radio xác nhận sẵn sàng trong phiên đó, có thể áp dụng lựa chọn ngay.

- Màn hình Mazda gốc hiển thị tất cả thiết bị ngay khi vào danh sách. Các ứng viên TPMS đứng trước khi sắp xếp. **Quét lại** đọc lại bảng hiện có và sắp xếp lại, không xóa bộ nhớ đệm của radio. Nếu trùng bốn ký tự cuối, màn hình thêm mã dòng tạm. Chỉ lưu khi đã đối chiếu được bộ thu.
- Trong **Bộ thu · 4 bánh**, dòng **Sau khi khởi động lại** chỉ hiện khi có thay đổi chờ áp dụng hoặc đang trong phiên quét. Lúc quét, trạng thái hiện ngay bên cạnh **Quét thiết bị BLE**. Chọn **Bộ đã lưu** để đổi giao thức, xem chẩn đoán hoặc quên bộ. Chỉ hiện mục 70mai khi có ứng viên hoặc bộ đã chọn. Màn hình dự phòng khi thiếu điều khiển Mazda không có bộ chọn mới.
- Khi đã đổi bộ hoặc giao thức và đang chờ khởi động lại, ẩn số đo nguồn cũ. Đặt lịch quét đơn thuần vẫn giữ số đo hiện tại. Muốn hạ cấp, hủy lịch quét rồi chọn **Tự động kết nối** trước. Bản cũ không hiểu ràng buộc `gatt`.
- Đã kiểm tra bằng dữ liệu tổng hợp và giả lập. Các tiêu chí trên xe bên dưới vẫn cần thử. Mã nguồn, thư viện ARM và tài liệu cùng nằm trong nhánh phát triển.

## Mục tiêu

Chủ xe có thể tìm bộ thu của mình ngay cả khi nó không quảng bá FFE0, phân biệt hai bộ cùng tên và yêu cầu xe chỉ kết nối đúng bộ đã chọn. Trên xe đang dùng THACO, người không mở tính năng này vẫn thấy hành vi cũ.

**Lựa chọn thiết kế quan trọng nhất** là tách quét, lưu và xác minh. Xe có thể thấy thiết bị BLE mà chưa biết dịch vụ GATT. Đã bật thông báo GATT cũng chưa đủ để hiển thị áp suất. Chỉ số đo mới giải mã hợp lệ mới được coi là dữ liệu hiện tại.

### Ví dụ khi chỉ có chế độ đặt lịch

Ví dụ xe đang tự kết nối THACO, chủ xe muốn thử ICAR C340 khi xe đang đỗ.

1. Vào **TPMS → Cài đặt → Thiết bị TPMS → Bộ thu · 4 bánh → Quét thiết bị BLE**.
2. Đọc thông báo **“Lần khởi động tới chỉ quét BLE, tạm ngừng số đo lốp. Tiếp tục?”** Chọn **Có** để đặt lịch hoặc **Không** để hủy. Kết nối hiện tại giữ nguyên.
3. Sau khi khởi động lại xe, mở lại trang này. Đối chiếu tên và đuôi địa chỉ với app ICAR. Nếu không chắc, tắt rồi bật nguồn bộ thu khi xe đang đỗ và quan sát thời điểm thấy gần nhất. Không tự chọn thiết bị có tín hiệu mạnh nhất.
4. Chọn đúng dòng, chọn **ICAR**, xác nhận thay nguồn. Kiểm tra đuôi địa chỉ ở **Bộ đã lưu** và nguồn ở **Sau khi khởi động lại**. Nếu bỏ qua bước này, xe trở về cấu hình trước đó ở lần khởi động tiếp theo.
5. Khởi động lại xe. Xe tìm đúng địa chỉ, kiểm tra GATT rồi đợi dữ liệu. Khi mới nhận được một bánh, màn hình ghi **“Đã nhận 1/4 bánh”**, ba bánh còn lại hiện `—`.

Ví dụ trên mô tả đường dự phòng khi cả hai thao tác đều thiếu xác nhận trực tiếp. Nếu có **Quét ngay**, thực hiện các bước ở đầu tài liệu.

## 1. Hiện trạng và phạm vi thay đổi

| Nguồn | Hành vi 1.0.13 | Đề xuất |
|---|---|---|
| THACO, ICAR, VIETMAP TW50 | Tự chọn ứng viên đầu tiên có thể kết nối theo dấu hiệu quảng bá | Giữ tự động làm mặc định. Thêm chọn đích danh một bộ theo địa chỉ, loại địa chỉ và giao thức |
| 70mai | Chọn bộ qua quảng bá, xem danh sách `receivers`, khởi động lại để dùng chế độ chỉ quét | Giữ đường hiện có. Không mở GATT cho bộ được nhận diện theo đường này |
| Cảm biến rời, gồm BT10, TP630, BR | Chọn từng bánh từ `near` | Giữ màn hình gán bánh và phép đảo vị trí hiện có |
| Cầu ESP32, `route=board` | Nhận dữ liệu qua cổng nối tiếp | Ẩn chức năng quét bằng radio Mazda. Không tự thay đổi route |

Trong [v3.c](v3/v3.c), `log_report()` đã đọc địa chỉ, loại địa chỉ, RSSI và dữ liệu quảng bá. Nó chọn ứng viên theo FFE0 hoặc tên chứa `CX5-`, `TTC`, `Vietmap TPMS` với ngoại lệ BT10. Dòng FIFO `A` và `B` chỉ chuyển tiếp hai nhóm quảng bá đã lọc. Khi kết nối GATT, radio ngừng quét. HMI hiện không có danh sách chung để chọn một bộ GATT.

[Wrapper](install/tpms-bds-wrapper.sh) quyết định `all` hay `scan` lúc khởi động. [Daemon](daemon/tpmsd.lua) đọc lựa chọn từ `sensors`. [Dịch vụ lệnh](daemon/tpms-cmd.lua) đã có `/receiver` dành cho 70mai và `/learn` dành cho từng bánh. Không dùng lại `/receiver?id=...` cho bộ GATT vì cùng một địa chỉ có thể dẫn tới hai cách nhận khác nhau.

**Ngoài phạm vi** — thu trực tiếp tín hiệu van RF 433,92 MHz, ghép đôi Bluetooth hệ thống, đổi ngưỡng trên bộ thu, đảo van trong phần cứng, cập nhật firmware, kết nối thử hàng loạt hoặc duy trì nhiều kết nối GATT cùng lúc.

## 2. Giao diện và trạng thái

Giữ trang **Thiết bị TPMS** và nhóm **Cảm biến rời · 1 bánh**. Trong nhóm **Bộ thu · 4 bánh**, dùng danh sách và hộp thoại gốc của Mazda. Ví dụ dưới đây dùng tên và địa chỉ giả.

```text
Bộ thu · 4 bánh
  Quét thiết bị BLE         Đang quét
  Tự động kết nối
  Sau khi khởi động lại     Tự động

Chọn thiết bị BLE
  Quét lại                  3 thiết bị
  TPMS       · …12AB        −42 dBm
  TPMS       · …38CD        −56 dBm
  Không tên  · …47EF        Chỉ xem

TPMS · …12AB
  Tự nhận diện
  ICAR                      thử nghiệm
  THACO
  VIETMAP TW50              thử nghiệm
  Chi tiết thiết bị
```

- Mở **Chi tiết thiết bị** để xem loại địa chỉ, RSSI, thời gian thấy gần nhất, khả năng kết nối và UUID **đã quảng bá** nếu có. Thiếu UUID ghi “Chưa thấy”. Không tự gắn nhãn C340.
- Hiện tất cả thiết bị kể cả thiết bị không tên, ưu tiên ứng viên có dấu hiệu TPMS. Dòng chỉ phát quảng bá không có nút kết nối. Thiết bị 70mai hoặc cảm biến rời đã nhận diện có lối sang màn hình tương ứng.
- Sau khi mở danh sách, giữ vị trí theo mã dòng. RSSI đổi không làm đảo thứ tự dưới núm xoay. Khi dòng đang chọn hết hạn, vô hiệu hóa xác nhận và giữ nguyên ngữ cảnh. Chỉ sắp lại khi người dùng chọn **Quét lại**.
- Trang chọn giao thức có **Tự nhận diện**, **ICAR**, **THACO**, **VIETMAP TW50**. “Tự nhận diện” chỉ xét các giao thức trên đúng bộ vừa chọn. “Tự động kết nối” ở trang cha bỏ ràng buộc địa chỉ. Hai thao tác có lời giải thích riêng.
- **Bộ đã lưu** cho đổi giao thức của đúng bộ đã lưu mà không phải quét lại. Đổi sang bộ khác cần vào phiên quét. Khi GATT không khớp, mục **Chẩn đoán** cho xem nguyên nhân và hướng dẫn xuất log qua công cụ thu log USB hiện có, không tự ghi ra USB.
- **Quên thiết bị** yêu cầu xác nhận, xóa lựa chọn bộ GATT và trở về tự động. Đổi giao thức hoặc quên bộ có hiệu lực trong phiên nếu radio xác nhận chuyển trực tiếp. Thay thế nguồn 70mai hoặc bốn cảm biến đã gán phải báo trước phần sẽ bị thay thế. **Hủy** và **Back** không thay đổi cấu hình đã lưu.
- Dùng tiếng Việt và tiếng Anh, ES5, `List2Ctrl` và hộp xác nhận theo [tpms.js](hmi/tpms.js). Chỉ cập nhật danh sách khi trang quét mở, tối đa một lần mỗi giây. Giữ núm xoay, cảm ứng, Back, khung Home/CarPlay và đường WebSocket/XHR hiện có.

| Trạng thái | Thông báo hoặc hành động |
|---|---|
| Đã đặt lịch quét | “Sẽ quét sau khi khởi động lại xe” và nút hủy lịch |
| Đang chờ radio / radio không hoạt động | Phân biệt chờ khởi động với radio không khả dụng. Không báo “không có thiết bị” khi chưa quét |
| Đã quét đủ một vòng, chưa thấy | “Chưa thấy bộ thu. Kiểm tra nguồn và thử ngắt kết nối app điện thoại.” |
| Đang tìm bộ đã lưu | Hiện đuôi địa chỉ. Không chuyển sang bộ khác, kể cả khi RSSI mạnh hơn |
| Đã kết nối, đang kiểm tra GATT | Chưa công bố số đo hay khẳng định đúng hãng |
| Đã bật thông báo, chưa có số đo | “Đang chờ dữ liệu lốp”. Sau 60 giây gợi ý kiểm tra bộ thu hoặc cảm biến đang ngủ, vẫn chờ theo chính sách từng hãng |
| Không khớp / nhiều giao thức phù hợp | Báo lý do, cho chọn lại giao thức hoặc quên bộ. Không tự thử lệnh của hãng khác |
| Mất kết nối hoặc số liệu quá hạn | Hiện mất kết nối hoặc `—` theo từng bánh. Nếu hiện số cũ phải ghi rõ “Lần cuối” và nguồn |

## 3. Chính sách radio và chọn đúng thiết bị

### Phiên quét một lần theo lịch dự phòng

- Chỉ khi chủ xe yêu cầu, wrapper nhận cờ quét một lần ở lần khởi động đủ điều kiện tiếp theo. Cờ này tạm ưu tiên hơn nguồn đã lưu, không ghi đè nguồn đó. Giữ các điều kiện `disabled`, `bds-off`, một lần preload mỗi boot, watchdog và cơ chế trả radio cho `bds` gốc.
- Trong phiên này dùng `TPMS_V3_STOP=scan`, bật active scan để nhận scan response. Giữ cửa sổ 15 ms/320 ms, vòng quét 8 giây và khoảng nghỉ hiện tại. Không tạo kết nối GATT, kể cả khi thấy THACO đầu tiên. **Quét lại** làm mới danh sách theo vòng quét tiếp theo, không mở radio thứ hai.
- Chỉ hạ xuống passive khi controller trả `0x11` hoặc `0x12` cho tham số active scan. Lỗi khác giữ xử lý dừng an toàn. Rời trang dừng cập nhật danh sách ở HMI. Phiên theo lịch kéo dài đến hết boot trừ khi chủ xe chuyển nguồn trực tiếp.
- Nếu cờ không đọc được hoặc không thể tiêu thụ một lần, bỏ qua yêu cầu, báo lỗi và giữ cấu hình trước. Không để xe tự quay lại phiên quét sau mỗi lần khởi động vì một file lỗi.

### Danh sách tạm

- Trong phiên quét, chuyển thêm bản ghi riêng từ C sang Lua. Khóa nội bộ là `(address_type, address)`. Ghép quảng bá và scan response cùng khóa trong một vòng. Thông tin “có thể kết nối” phải đến từ quảng bá connectable, không suy từ scan response. Tên đầy đủ ưu tiên hơn tên rút gọn.
- Đề xuất tối đa 32 dòng, hết hạn sau 90 giây theo uptime của xe. Chỉ cho lưu địa chỉ đã thấy quảng bá connectable trong 45 giây gần nhất. Mục quá hạn cần được thấy lại. Tránh loại dòng đang chọn chỉ vì có nhiều thiết bị mới.
- Chỉ lưu dài hạn địa chỉ public hoặc random static cùng loại địa chỉ. Với địa chỉ riêng tư thay đổi hoặc kiểu chưa hỗ trợ, cho xem và báo lý do không thể lưu ổn định. Không nhận lại bằng tên, RSSI hoặc một phần MAC. Địa chỉ là bộ lọc kết nối, không phải chứng thực danh tính.
- Không tăng số dòng trong cache `near` và `receivers` hiện có. Giới hạn và gộp dữ liệu trước khi ghi FIFO không chặn. Ưu tiên số đo và heartbeat khi quá tải. Không cấp phát động, tạo luồng hoặc chờ đọc file trong hook của `bds`.

### Kết nối bộ đã lưu

1. Áp dụng bộ lọc địa chỉ và loại địa chỉ **trước** logic chọn ứng viên đầu tiên. Cho phép đúng bộ đã lưu đi tới khám phá GATT dù thiếu FFE0 trong quảng bá. Vẫn yêu cầu sự kiện connectable. Không mở rộng điều kiện này cho chế độ tự động.
2. Áp dụng cùng ràng buộc ở kết nối lại trực tiếp, quét lại sau mất sóng và khi đích từ chối kết nối. Bộ B đến trước, bộ A mất nguồn hoặc đổi địa chỉ đều không được làm xe chọn B.
3. Với bộ đã chọn, khám phá đủ dịch vụ, đặc tính và descriptor trong phạm vi handle tương ứng. So UUID rút gọn hoặc đủ 128 bit theo Bluetooth base chuẩn. Chỉ bật notify bằng `01 00` tại CCCD `2902` tìm thấy đúng phạm vi. Không đoán handle, không thử indicate nếu chỉ thấy thuộc tính indicate.
4. Nếu chọn đích danh hãng, chỉ xét hàng đó. Nếu chọn tự nhận diện, phải có đúng một hàng phù hợp sau khi xét hết các trang GATT. Khi mơ hồ, dừng trước khi ghi CCCD và đề nghị chọn hãng. Không dùng ưu tiên FFE1 của chế độ tự động trong nhánh thủ công.

| Giao thức | Điều kiện GATT trong nhánh thủ công | Dữ liệu để xác nhận | Ghi ứng dụng |
|---|---|---|---|
| [ICAR](ICAR.md) | FFE0 → FFE4 notify | FC08 hoặc FC09 hợp lệ, bánh 1–4 | Không ghi FFE9, không yêu cầu FFE5 để đọc |
| [THACO](PROTOCOL.md) | FFE0 → FFE1 notify và write without response | Khung đo `55 AA` đủ 9 byte, đúng checksum và có số đo | Chỉ gửi `42 4C 45` theo trình tự cũ nếu người dùng chọn rõ THACO và quảng bá có tên THACO đã biết |
| [VIETMAP TW50](TW50.md) | FFE0 → FFE2 notify, đối chiếu FFE1 write | Sự kiện `80 81`…`80 84` qua bộ giải mã TW50 hiện có | Không ghi FFE1, khóa, cấu hình hay lệnh đọc thử |

Với THACO tự nhận diện hoặc thiếu dấu hiệu tên, thử nhận notify mà không gửi lệnh khởi động. Nếu im lặng, báo chờ dữ liệu. Chế độ tự động cũ giữ nguyên. Không gửi `BLE` cho một thiết bị bất kỳ chỉ vì có FFE1. Không ghép đôi hay gửi lệnh để dò giao thức.

## 4. Dữ liệu và hợp đồng giữa các thành phần

Các trường và lệnh dưới đây dùng cho đường phần mềm. Mục tiêu là có một nguồn cấu hình duy nhất, phân biệt được cấu hình đã lưu với radio thực tế, kể cả khi cả hai đều có `radio_mode=all`.

| Thành phần | Trách nhiệm |
|---|---|
| `install/tpms-bds-wrapper.sh` | Đọc lựa chọn lúc boot, tiêu thụ cờ `scan-next`, chuyển cấu hình đã kiểm tra cho v3, ghi trạng thái boot vào `/tmp/tpms`. Xóa dấu phiên cũ nếu chuyển về stock |
| `v3/v3.c` | Lọc địa chỉ, khám phá GATT và phát sự kiện phiên. Không để log quảng bá chung ghi tên, MAC hay payload của thiết bị xung quanh |
| `daemon/tpmsd.lua` | Duy trì bảng quét tạm, kiểm tra phiên, giải mã, tính tuổi dữ liệu và công bố trạng thái |
| `daemon/tpms-cmd.lua` | Phục vụ trang quét trên loopback 8766, xác nhận dòng còn hiệu lực, ghi cấu hình nguyên tử |
| `hmi/tpms.js` | Hiển thị trạng thái thật, giữ lựa chọn theo mã dòng, chỉ báo đã lưu khi đọc lại thấy cấu hình khớp |

### Lưu cấu hình

Dùng một dòng trong `/data_persist/tpms/sensors`. Giữ nguyên hai cú pháp cũ. Ví dụ dùng địa chỉ giả.

```text
fl - fr - rl - rr -
fl 801122334455 fr - rl - rr -
70mai aabbccddeeff
gatt public aabbccdd12ab icar
```

- Mỗi ví dụ là một cấu hình độc lập. Không có file hoặc bốn dấu `-` tương ứng tự động. Dòng `gatt` chỉ nhận `public|static`, đúng 12 chữ số hex theo thứ tự hiển thị, `auto|icar|thaco|tw50`. Chuẩn hóa chữ thường. Không lưu tên, RSSI hay handle. Dữ liệu hỏng mang tiền tố `gatt` phải chặn kết nối GATT và cho phép khôi phục tự động có xác nhận.
- Dùng file tạm cùng thư mục và rename, khóa các thao tác đổi nguồn kể cả `/learn` và `/receiver`. Không source cấu hình. Giữ cấu hình cũ khi ghi thất bại. Đổi nguồn không thay `map`, ngưỡng cảnh báo, route hoặc cờ `active-scan` của chủ xe.
- Cờ riêng `/data_persist/tpms/scan-next` chỉ có giá trị `1`. Không cho đổi nguồn khi còn lịch quét chưa tiêu thụ, hiển thị lựa chọn hủy lịch trước. Khi hạ cấp về bản chưa hiểu `gatt`, phải thông báo mất ràng buộc địa chỉ và hướng dẫn chuyển về tự động trước.

### Phiên quét và lệnh HMI

- Bổ sung dòng FIFO `D <round> <type> <addr> <event> <rssi> <hint> <ad_hex>` riêng cho phiên quét. `round` là số vòng, `type` và `event` là mã HCI, địa chỉ theo thứ tự như dòng `A/B`. Kiểm độ dài, cấu trúc AD, miền giá trị và số trường trước khi ghép. Không coi `D` là số đo. `hint` là `T` (ứng viên bộ thu), `A` (có dấu hiệu cảm biến), `B` (ứng viên 70mai) hoặc `-`. C giới hạn 48 bản ghi D mỗi giây. `J active|passive <rounds>` báo chế độ và số vòng đã xong.
- Khi chọn đích danh, mọi dòng dữ liệu đều mang mã kết nối `K <epoch> F|C|V <hex>` cho THACO, ICAR hoặc TW50. Heartbeat dùng `K <epoch> <phase> H <state> <age_ms> <rssi>`. Chế độ tự động giữ định dạng cũ.
- Bảng riêng trong `/tmp/tpms` ánh xạ mã dòng sang địa chỉ thật. `GET /ble/list` trả phiên bản cấu hình `rev`, mã phiên, mã dòng tạm, tên đã làm sạch, đuôi địa chỉ, RSSI, tuổi, khả năng kết nối, khả năng lưu và gợi ý giao thức. Không trả MAC đầy đủ hay quảng bá thô. Không nhúng danh sách vào feed thường xuyên.
- Mọi POST yêu cầu `rev=<mã cấu hình>&` ở đầu nội dung. Dùng `POST /ble/scan-next` với `enable=1|0`, `POST /ble/select` với `session`, `id`, `profile`, `POST /ble/profile` với `profile`, `POST /ble/forget` với `confirm=1`. `POST /ble/source` dùng `receiver=<id>` hoặc `w=<wheel>&id=<id>` khi chuyển qua danh sách 70mai hoặc gán bánh. Mã `rev` kiểm tra cấu hình còn khớp, không phải khóa bảo mật. Riêng lựa chọn GATT dùng mã phiên và dòng do xe cấp, không nhận MAC tùy ý từ URL. Kiểm tra lại tại thời điểm ghi. Từ chối mã cũ, dòng hết hạn, khóa trùng, yêu cầu quá dài và lựa chọn đã bị thay đổi.
- Phản hồi `200` kèm trạng thái đã lưu, `400` với dữ liệu sai, `409` với trạng thái đã đổi, `500` nếu không ghi được. Handler hiện thiên về GET, cần thử POST trên Opera ARM với trang HMI thật. Giới hạn ở loopback và HMI được phép, kiểm tra nguồn yêu cầu và mã phiên. Không sao chép CORS `*` hoặc fallback bằng ảnh cho lệnh đổi bộ. Nếu không xác nhận được kết quả, đọc lại trạng thái trước khi thử lại.
- Không dùng tên BLE làm HTML, tên file hoặc lệnh shell. Giới hạn tên hiển thị, loại ký tự điều khiển, escape JSON và hiển thị dưới dạng text. Log chẩn đoán BLE và bản xuất qua [cmu-logs.sh](install/cmu-logs.sh) chỉ chứa lý do thất bại, giao thức, UUID cần thiết, số khung đúng/sai và thời điểm tương đối. Không xuất bảng tạm, file lựa chọn, tên thật, địa chỉ đầy đủ ở cả dạng liền lẫn có dấu hoặc quảng bá thô.

### Trạng thái trên feed

Ví dụ đã chọn ICAR trong phiên chỉ quét, chưa khởi động lại. Đây là phần trích bổ sung cho `data.json`.

```json
{
  "radio_mode": "scan",
  "pending_restart": true,
  "connected": false,
  "age": null,
  "ble": {
    "active": "discovery",
    "desired": "gatt",
    "scan_next": false,
    "saved": { "suffix": "12AB", "profile": "icar" },
    "state": "scanning",
    "valid_wheels": 0
  }
}
```

- `active` phản ánh chế độ radio xác nhận hoặc cấu hình boot khi dùng đường dự phòng. `desired` phản ánh nguồn đã lưu. Các giá trị nguồn gồm `auto`, `gatt`, `70mai`, `sensors`. `active` còn có `discovery` hoặc `unknown`.
- Với đường dự phòng, tính `pending_restart` theo lịch và toàn bộ cấu hình boot, kể cả địa chỉ, loại địa chỉ và profile. Đổi A sang B vẫn pending dù cả hai dùng `all`. Với đường trực tiếp, dùng `switching` cho khoảng chờ radio áp dụng.
- Trong lúc chờ, nếu vẫn nhận dữ liệu từ A thì chỉ hiển thị với nhãn A đang dùng. Nếu không xác định được nguồn, ẩn số. Trong phiên chỉ quét không hiển thị số từ bộ GATT cũ. Không lấy lựa chọn vừa lưu để gắn nhãn cho khung cũ.
- Mỗi kết nối có mã phiên riêng. Xóa khung dở, số đo, trạng thái cảnh báo, giới hạn do bộ cũ gửi và mốc thời gian khi đổi phiên. Loại khung đến muộn hoặc mất thông tin nguồn. Phải khôi phục được thông tin phiên nếu daemon mở FIFO muộn và bỏ lỡ thông báo đầu. Không phục hồi `last` của bộ A cho B.
- `connected` cần số đo hợp lệ còn hạn của đúng nguồn. `valid_wheels` đếm bánh khác nhau còn hạn, không đếm số gói. Giữ ngưỡng hiện hành riêng từng hãng, gồm 600 giây cho ICAR/TW50. Heartbeat, ACK, khung sai, lỗi cảm biến và hoạt động quét không làm mới tuổi số đo.

## 5. ICAR C340 và phần giải mã cần bổ sung

Phân tích tĩnh `vn.icar.tpms` 1.01.14, 1.03.05 và 1.03.07 cho thấy app có thể quét không lọc FFE0 trước khi kết nối. Đường BLE đã đọc dùng FFE0/FFE4. Chưa có bằng chứng gán C340 cho một profile cụ thể, tên quảng bá, UUID quảng bá hoặc cơ chế tự phát dữ liệu sau CCCD. Giữ nhãn **ICAR thử nghiệm**.

Tách việc mở rộng decoder thành thay đổi có thể kiểm thử riêng. **Điều kiện để nghiệm thu luồng ICAR mới** là cả FC08 và FC09 đều qua replay. Hiện 1.0.13 chỉ đọc FC08.

| Trường, offset từ 0 | FC08 | FC09 |
|---|---|---|
| Độ dài | 10 byte | 11 byte |
| Bánh, trạng thái | Byte 3 từ 1 đến 4, byte 4 là status | Như FC08 |
| Áp suất bar | Byte 5 chia 10 | `(256 × b5 + b6) / 145` |
| Nhiệt độ °C | Byte 6, khi bằng 0 lấy byte 7 theo app | Byte 7 không dấu, giữ 0 |
| Kiểm tra | XOR byte 0–8 bằng byte 9 | XOR byte 0–9 bằng byte 10 |

Giữ giới hạn hiển thị 0–6,5 bar và 0–125 °C. Status đúng bằng `04` đặt `low_batt=true`, không suy ra phần trăm pin. FC08 status `03` xử lý lỗi cảm biến theo hai APK 1.03.x, không làm mới số đo. Bản 1.01.14 không có phép đổi này. Không áp nghĩa `03` sang FC09 hoặc đoán các tổ hợp bit khác. Giữ xử lý khung bị chia nhỏ, nhiều khung nối tiếp và tái đồng bộ sau lỗi.

| Vector tổng hợp | Kết quả mong đợi sau khi triển khai |
|---|---|
| `FC08000100171E0000FC` | Bánh 1, 2,3 bar, 30 °C |
| `FC09000100015C1E0000B7` | Bánh 1, 2,4 bar, 30 °C |
| `FC08000104171E0000F8` | Bánh 1, 2,3 bar, 30 °C, pin yếu |
| `FC08000103171E0000FF` | Bánh 1 lỗi, không công bố 2,3 bar như số mới |
| `FC09000100015C1E0000B6` | XOR sai, bỏ khung, không đổi tuổi |

## 6. Tiêu chí nghiệm thu

Bảng dưới đây là tiêu chí mục tiêu. Kết quả kiểm tra ngày 17/12/2026 được ghi riêng ở cuối. BLE-11 chưa chạy.

| ID | Phép thử | Điều kiện đạt |
|---|---|---|
| BLE-01 | Nâng cấp từ 1.0.13 không chọn quét | Luồng tự động THACO, ICAR, TW50, 70mai, cảm biến rời và route board giữ hành vi cũ |
| BLE-02 | Đặt lịch, hủy lịch, đặt lại, boot vào quét, không chọn rồi boot tiếp | Không khởi động lại `bds` từ UI. Không kết nối GATT trong phiên quét. Cấu hình cũ tự trở lại |
| BLE-03 | Hai bộ cùng tên, B mạnh hơn và đến trước A. A không quảng bá FFE0 | Chỉ kết nối A đã lưu, kể cả sau reconnect. A vắng mặt thì chờ A |
| BLE-04 | MAC giống nhau khác loại, địa chỉ xoay, chỉ có scan response, thiết bị không tên, tràn cache | Không ghép nhầm, không cho lưu dòng không đủ điều kiện, danh sách hữu hạn, núm xoay không chọn nhầm |
| BLE-05 | GATT có cả FFE1 notify + write và FFE4 notify, UUID vendor gần giống, CCCD ở characteristic khác, chỉ indicate, discovery lỗi | Tự nhận diện từ chối mơ hồ. Đổi profile đã lưu sang ICAR chỉ chọn đúng FFE4 notify và CCCD. Không ghi lệnh THACO sang bộ lạ |
| BLE-06 | Chuyển A → B cùng mode, 70mai → ICAR, bộ GATT → cảm biến rời, mất FIFO, reboot, file lỗi | Pending chính xác. Không rò số cũ, không tự chọn lại A khi B vắng mặt, không mất map |
| BLE-07 | Replay vector mục 5, khung phân mảnh, ACK, ngưỡng hiển thị, từng bánh hết hạn | Đúng đơn vị, cảnh báo và tuổi. Một bánh có dữ liệu không khiến cả bốn cùng hiện số |
| BLE-08 | Tên lạ, yêu cầu cũ hoặc lặp, lỗi ghi file, kiểm log và USB | Không chạy nội dung tên thiết bị, không đổi cấu hình sai, không lộ định danh của danh sách quét |
| BLE-09 | Active scan bị từ chối, preload bị tắt, `bds` khởi động lần hai | Chỉ fallback ở hai mã đã xác định. Giữ watchdog và đường stock. HMI báo đúng tình trạng |
| BLE-10 | HMI 800×480 trên giả lập, xoay/chọn/Back, chạm, đổi Home/CarPlay | Hai lượt GUI qua, ES5 hợp lệ, không nhân đôi thao tác, không thêm timer tồn tại sau khi đóng trang |
| BLE-11 | CMU thật cùng điện thoại, cuộc gọi, CarPlay và hai bộ thu gần nhau | Xác nhận đúng đích, reconnect, hoạt động Bluetooth gốc và số đo bốn bánh đối chiếu app hãng |

### Thứ tự kiểm thử

1. Kiểm tra daemon và replay với `test_tpmsd.py`, `test_icar.py`, `test_discovery.py`, `test_tw50.py`, `test_vietmap.py`, `test_ws_service.py` và test mới cho đổi phiên, chọn bộ, mất FIFO.
2. Chạy `test_receivers.js`, `test_feed_ws.js`, kiểm tra ES5, GUI hai lượt. Thử riêng khả năng gửi lệnh và nhận phản hồi của Opera 12 trên trang HMI.
3. Thử wrapper, cài đặt, rollback và thu log bằng máy giả, gồm `test_wrapper.py`, `test_install.py`, `test_cmu_logs.py`. Kiểm tra BusyBox ash và LF.
4. Chạy `sh tpms/v3/run_tests.sh --arm` trên Linux. Các bài tích hợp dùng chung `/tmp/v3-*` nên chạy tuần tự. Thư viện ARM phải qua kiểm tra loader của repo trước khi đưa vào kit.
5. Trên xe đang đỗ, ghi phiên bản, tên/model bộ thu, loại địa chỉ, quảng bá, GATT, thời gian đến số đo đầu tiên, kết quả bốn bánh, mất nguồn và kết nối lại. Kiểm tra trường hợp app điện thoại đang giữ kết nối. Ẩn định danh khi chia sẻ kết quả.

**Mốc kết luận** — Qua replay chỉ xác nhận bộ giải mã. Qua giả lập chỉ xác nhận các tình huống đã mô phỏng. Chỉ công bố tương thích C340 sau khi có quảng bá, GATT, khung thật và kết quả đối chiếu bốn bánh trên CMU.

## Kiểm tra quét ngay ngày 17/12/2026

- `run_tests.sh --arm` qua 448 kiểm tra unit trên x64 và 448 trên QEMU ARM, 184 kiểm tra tích hợp. Preload thật trên PTY với chip giả chuyển từ tự động sang quét tạm rồi sang cảm biến rời trong cùng tiến trình. Có thử phản hồi Disconnect muộn, cuộc đua hủy kết nối, lỗi profile, chờ khe lệnh và khôi phục địa chỉ khi hết giờ. GCC 9.4, chỉ GLIBC_2.4, relocation và ELF flags qua kiểm tra so với v1.
- Qua các bài daemon, WebSocket, wrapper, cài đặt, thu log và ba bài Node HMI. Lua đọc FIFO liên tục qua nhiều lần đổi nguồn, từ chối phiên cũ và không khôi phục số ICAR khi chưa có khung mới. Edge với dữ liệu tổng hợp kiểm tra Back, lưu ICAR, gán TP630 trước trái và đặt lịch dự phòng. JS qua kiểm tra ES5.
- Chưa thử trên xe, trên Opera ARM với giao diện này hoặc với C340 thật. Cần kiểm tra BLE-11 bên dưới, đặc biệt sau cuộc gọi và khi quay về chế độ tự động.

## Kiểm tra bản đặt lịch ngày 17/12/2026

- **BLE-01, 02, 06, 09** — Đã chạy tuần tự các bài `tpms/daemon/test*.py` và `tpms/install/test*.py` trong WSL. Qua các tình huống đặt, hủy và tiêu thụ lịch một lần, khôi phục bộ cũ khi không chọn, khởi động lại bds về stock, route board, cấu hình lỗi và chuyển nguồn. Hai script wrapper và thu log qua kiểm tra cú pháp bằng BusyBox ARM.
- **BLE-03, 04, 05** — Các bài C kiểm tra đúng địa chỉ và loại, kết nối lại, FFE0, FFE1/2/4, giới hạn descriptor, hai CCCD ở hai trang, thiếu dịch vụ, indicate và profile mơ hồ. Lua kiểm tra ghép scan response, địa chỉ riêng tư, tên lạ, 32 dòng, hết hạn, đổi phiên và loại khung sai nguồn. Trong bài tích hợp với tty và FIFO thật trên Linux, THACO giả phát trước ở −32 dBm. ICAR giả ở −58 dBm không quảng bá FFE0. Lệnh tạo kết nối chỉ chứa địa chỉ và loại đã lưu. Radio tìm FFE0 và FFE4, chỉ ghi CCCD rồi chuyển thông báo ICAR vào FIFO. Không thử trên sóng thật.
- **Thư viện** — `sh tpms/v3/run_tests.sh --arm` qua 23 kiểm tra ghép BTS, 433 kiểm tra đơn vị trên x64, 170 kiểm tra tích hợp và 433 kiểm tra đơn vị trên ARM. Loader chỉ cần `GLIBC_2.4`, không thêm loại relocation hoặc symbol so với v1, cùng cờ ELF. SHA-256 của `libtpms-v3.so` là `f1438c89c963694ee9fa111b191fed38597f701a2da8bc2a14948d8c62740db7`.
- **BLE-07** — `test_icar.py` qua 52 kiểm tra, gồm 10 vị trí chia FC09, XOR, nhiệt độ 0, pin yếu và lỗi FC08. `test_quality_live.py` kiểm tra FIFO thật trên Linux. Không có capture C340.
- **BLE-08, 10** — `test_receivers.js`, `test_feed_ws.js`, `test_prefs.js` và Acorn ES5 qua. Hai lượt `sim_check_frames.py all` trên Edge qua, gồm 68/68 bước focus mỗi lượt. Sau khi rút gọn giao diện, `sim_check_ble.py` qua cả tiếng Việt và tiếng Anh ở 800×480 trên Edge. Đã kiểm tra danh sách trùng tên, dòng hết hạn, quay về đúng dòng từ trang chi tiết, lưu, chẩn đoán trước và sau khi đổi nguồn, đặt và hủy lịch với phản hồi giả lập. Opera ARM 12.10 chạy trang `file://` tối giản với hàm `bleRequest`, lấy danh sách và POST chọn ICAR thành công tới BusyBox và Lua ARM. Chưa chạy toàn bộ màn hình Mazda trên Opera xe.
- **Giới hạn** — Trang **Chẩn đoán** hiển thị trạng thái, hướng dẫn xuất log và hai bộ đếm khi bộ đã lưu đang được dùng. Khi chờ đổi bộ, trang này ẩn bộ đếm của phiên cũ. Khi đã chọn bộ, `ble.accepted` và `ble.rejected` trong JSON đếm bản ghi đo được nhận và bị loại trong phiên. Bỏ qua ACK, mảnh chưa đủ và nhiễu không nhận diện được. Không dùng các bộ đếm này để tính tỷ lệ mất gói vô tuyến. Nguồn radio dựa vào marker wrapper và heartbeat. Đã giả lập lỗi tạo file tạm để kiểm tra giữ nguyên nguồn cũ. Chưa thử lỗi flash hay tải radio trên xe. Cần chạy BLE-11 trên CMU thật, gồm cuộc gọi, CarPlay, hai bộ gần nhau và đối chiếu bốn bánh.
