# Cài kit TPMS mã hóa và mở giao diện trên emu

Ngày: 2026-11-03. **Cài vào CMU giả thành công; giao diện từ các file vừa
cài chạy được trên Opera ARM gốc.** Không phải cài qua updater của một CMU
VM hoàn chỉnh hay thử trên xe.

## Artifact và bước cài mới

- Kit `mzd-connect-tpms-1.0.6-encrypted-notice-usb.zip`, đúng bản trên Release
  v1.0.6; SHA-256
  `05720f773ad5ce0256d3f114a25c147d18862ee3c23d754ace40422ab6f71c1e`.
- Giải nén vào USB fixture mới, chạy shared menu → wrapper mã hóa → loader
  kiểm RSA/giải mã RAM → `tpms-touch.sh` → installer thật. Không rewrite hay
  ký lại payload để test; dialog tự trả lời theo fixture, mount/reboot/native
  services là stub trong chroot riêng, không tác động host hoặc USB thật.
- Inner checker: **42 ok, 0 changed, 0 missing, 0 unlisted, 0 invalid**.
- Installer trả **75**, yêu cầu restart. Backup, log và precheck được giữ;
  stage RAM dọn sạch. Lượt này giữ app đã cài để thử UI, không gỡ lại nó.
- HMI đã cài: JS SHA-256
  `0b5ce3245aa931e78a5cc9dc0fd54820299e5cc9c1cd2d2cd4af38d9bda76178`;
  CSS `1e79542bf82d1c713884e38e91529190752b8bab5b4b79e90026ab8ac1cbed1d`.
  Khớp source và bytes HTTP thực sự phục vụ cho Opera.

## Giao diện đã chạy

Opera **12.10 / Presto 2.12.362, Linux armv7l**, lấy từ firmware:
SHA-256 `0807ab186b322f6b1c3f745ca0d438e838d40fa0fc068dfc0f5aa5cc2202b724`.
HMI stock chạy trong QEMU user-mode với Mesa/bridge; MMUI và receiver là giả.
Loader được đọc từ developer file do installer vừa tạo; HMI được phục vụ
trực tiếp từ `/data_persist/tpms/hmi` trong filesystem vừa cài, không trỏ repo.

| Kiểm tra | Kết quả/ảnh |
|---|---|
| Home có widget và bốn áp suất | `01-home.png` |
| Applications có Cảm biến lốp (TPMS) | `02-applications.png` |
| Mở màn hình lốp, 2.2 bar và nhiệt độ | `03-tyres-normal.png` |
| Đổi feed, hai bánh trước 1.4/1.5 bar và cảnh báo thấp | `04-low-pressure.png` |
| Ngắt feed, hiện Chưa kết nối và giá trị cũ chuyển xám | `05-disconnected.png` |
| Cài đặt bằng List2 native, `native=true` | `06-settings.png` |
| Context CarPlay có hộp TPMS riêng | `07-carplay.png` |
| Trở về Home, widget Home hiện lại | `08-return-home.png` |

**11/11 kiểm tra của lượt UI cuối pass**: tám trạng thái trên, hai đối chiếu
hash JS/CSS thực sự được phục vụ, và không có JavaScript error trong telemetry.
Đã xem ảnh Home, normal, low, disconnect, Settings, CarPlay và return Home;
chữ, font và số đọc được. Đây là bộ kiểm hữu hạn của lượt cài/UI này, không
phải chạy lại toàn bộ GUI regression suite hoặc chứng nhận ổn định dài hạn.

## Các điều chỉnh riêng của đầu đo

- Namespace mạng riêng cho emu, không ảnh hưởng simulator Windows đang mở.
- Profile Opera chép riêng, bật webfont và chèn font Tipperary của firmware
  trong trang/iframe để xử lý giới hạn font của emu. Không sửa file app.
- MMUI gửi context giả và receiver đưa frame THACO giả. Mở app qua callback
  Applications của HMI, mở Settings bằng DOM event của fixture. Không thay
  các hàm `framework.getCurrentApp/getCurrCtxtId` để giả kết quả kiểm.
- Backend giả không có WS TPMS (`/ws` trả 400); app chuyển sang **XHR HTTP**
  đúng đường fallback. Lượt này không kiểm WebSocket production.
- Ảnh CarPlay chỉ có hộp TPMS trên nền đen vì không có video CarPlay thật.
- Các log WS đóng không có close frame ở cuối lượt xảy ra khi controller
  chủ động dừng Opera; JavaScript error list trong lượt là rỗng.

## Bằng chứng và giới hạn

Workspace ảnh/log/JSON:
`C:/Users/ADMIN/Documents/ChatGPT/Work/tpms-encrypted-emu-1.0.6/`.
Xem `install.json`, `ui-result.json`, `telemetry.json`, `served-assets.json`,
`run-a4.log` và tám ảnh. Runner riêng `run_emu.py`; filesystem và runtime ở
`/home/linux/tpms-encrypted-emu-106/`. Các lượt đầu được giữ trong attempt
folders/logs: a1/a2 thiếu probe do trang stock bypass send helper; a3 dừng
vì điều kiện test tìm sai câu mất kết nối tiếng Việt. Không sửa sản phẩm
để qua các lỗi đầu đo; lượt a4 hoàn tất cả tám trạng thái.

Không có kernel/root/Mesa image đầy đủ cho software-system VM trong workspace
hiện tại, nên chưa thử updater parser/TouchTune trigger hoặc reboot/service
boot của VM hoàn chỉnh. Chưa thử BLE/bộ thu thật, thoại/video CarPlay, núm hay
touch vật lý, và chưa đo Opera RAM dài hạn. Native Ump3 toolbar không phải
mục nghiệm thu của lượt này. **Emu không phải xe.**

Các tiến trình Opera/bridge của lượt đã dừng; không dừng simulator hay tiến
trình của người dùng. Không sửa source sản phẩm hoặc đổi asset Release.
Báo cáo được đưa vào repo theo yêu cầu commit/push sau khi thử emu; ảnh,
raw telemetry và filesystem chứa firmware vẫn giữ riêng ở workspace nêu trên.
