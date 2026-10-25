# Bàn giao cho Codex — sửa nốt bản review 7694c6f

## Trạng thái xử lý — 26/10/2026

Nội dung bên dưới là review tại thời điểm bàn giao. Sau đó, chủ repo đã
duyệt push và merge vào `multi-brand` tại `515adf5`. Lỗi self-test đã được
tái hiện và sửa: cả hai assertion BR đều cần thêm `estimated`/`invalid`.
Các kiểm tra nêu ở mục 2 đã chạy lại và PASS; chi tiết trong
`VALIDATION-REVIEW-0.9.15.md`. Không đổi runtime hay thư viện ARM.
Giữ version 0.9.15 vì phần sửa bổ sung chỉ gồm self-test và tài liệu.

---

Ngày 26/10/2026. Người review: ZCode (GLM). Đối tượng: commit `7694c6f`
("Address multi-brand review data validity and experimental UI") trên nhánh
local `review/multi-brand-data-validity`, đứng sau `639dc82` đúng 1 commit,
chưa push.

**Kết luận review: NỘI DUNG ĐỒNG Ý. Có đúng 1 lỗi cần sửa trước khi gộp
vào `multi-brand`.** Lỗi dưới đây là kết quả chạy thật, không phải phỏng đoán.

---

## 1. Việc cần làm (duy nhất): vá self-test của `tpms/decoder.py`

**Hiện tượng:** `python3 tpms/decoder.py` FAIL với:

```
AssertionError: {'p': 0.8, 'temp': 19, 'volt': 2.9, 'alarm': False,
                 'estimated': True, 'invalid': False}
```

**Nguyên nhân:** commit `7694c6f` sửa `decode_adv` cho BR (thêm hai key
`estimated` và `invalid`, dòng ~118–119) nhưng quên cập nhật assertion cuối
file (dòng ~182) vẫn kỳ vọng dict cũ:

```python
assert b == "BR" and r == {"p": 0.8, "temp": 19, "volt": 2.9, "alarm": False}, r   # 11.6 psi
```

**Sửa một dòng** — thêm hai key vào dict kỳ vọng:

```python
assert b == "BR" and r == {"p": 0.8, "temp": 19, "volt": 2.9, "alarm": False,
                           "estimated": True, "invalid": False}, r   # 11.6 psi
```

**Nguyên nhân lọt:** bảng test trong `VALIDATION-REVIEW-0.9.15.md` của
commit này không có dòng `python3 tpms/decoder.py` (ở `VALIDATION-0.9.15`
của `639dc82` nó từng được chạy và PASS — đây là regression do chính commit
sửa review gây ra). Sau khi vá, **thêm dòng này vào bảng VALIDATION** (hoặc ghi
rõ đã chạy lại) để không hỏng lại lần sau.

## 2. Cách verify sau khi vá (WSL Ubuntu-24.04, chạy TUẦN TỰ)

```sh
cd <repo>   # bản checkout nhánh review/multi-brand-data-validity đã vá
python3 tpms/decoder.py            # phải in: decoder self-test OK
~/.venv-tpms-tests/bin/python tpms/daemon/test_tpmsd.py        # all tests passed
~/.venv-tpms-tests/bin/python tpms/daemon/test_icar.py         # 37 checks
~/.venv-tpms-tests/bin/python tpms/daemon/test_discovery.py    # 13 checks
~/.venv-tpms-tests/bin/python tpms/daemon/test_quality.py      # 19 checks
~/.venv-tpms-tests/bin/python tpms/daemon/test_quality_live.py # 2 checks
BUSYBOX=$HOME/carbb python3 tpms/install/test_wrapper.py       # busybox xe qua qemu
node tpms/hmi/test_receivers.js && node --check tpms/hmi/tpms.js   # node TRÊN WINDOWS
```

Không cần build lại thư viện ARM: `7694c6f` không sửa `v3.c`, `.so` giữ nguyên
sha256 `5590cb0df4f33286854dd4bac788387c93f922a386b4196cdd2c850fbacea2d4`.

## 3. Những gì review độc lập đã xác nhận PASS (không cần làm lại)

Toàn bộ đã chạy lại trên bản `7694c6f` y như commit, KHÔNG tính lần chạy này
của `decoder.py`:

- `test_tpmsd.py`, `test_icar.py` (37), `test_discovery.py` (13),
  `test_quality.py` (19), `test_quality_live.py` (2): PASS.
- `test_wrapper.py` host sh + BusyBox 1.19.2 của xe qua qemu (`~/carbb`),
  `test_install.py`, `test_cmu_logs.py`: PASS.
- `node tpms/hmi/test_receivers.js` → "Review HMI metadata/pending/per-wheel
  stale checks passed"; `node --check tpms/hmi/tpms.js`: OK.
- `run_tests.sh --arm` (LD_LIBRARY_PATH cho readelf, xem mục 5):
  23 BTS / 384 unit x64 / 130 integration / 384 unit qemu-arm,
  ALL TESTS PASS; `.so` so byte với bản commit: giống hệt.

Đánh giá nội dung: các fix P0/P1/P2 đúng hướng và trung thực — ICAR invalid
không refresh last-valid và xuất JSON không cần heartbeat; BR estimated/âm →
null không clamp; per-wheel stale; HMI không ghi estimated/stale/invalid vào
flash (`savedPair` trả `-,-`); marker `radio-mode` bị xóa khi chạy stock nên
không báo pending nhầm.

## 4. Các mục KHÔNG giải quyết bằng code — đừng "sửa" thêm

- **Bằng chứng phần cứng ICAR/70mai (P0 gốc):** vẫn chưa có. Giữ experimental,
  không tự điền company ID, không bịa sentinel, không thêm lệnh activation.
  Bước quyết định: capture GATT/AD thật + so 4 bánh với app gốc.
- **Pin MAC ICAR/THACO:** docs đã ghi "kết nối candidate đầu tiên"; chỉ mở
  rộng sau khi thử 2 receiver thật.
- **Phần trăm thành công/tương thích:** không công bố số từ test synthetic.
- `v3.c`, thư viện ARM, HMI layout: không đổi trong phạm vi fix này.

## 5. Lưu ý môi trường (máy này)

- WSL `Ubuntu-24.04`; toolchain xe `~/focal-armel` (GCC 9.4.0 armel);
  busybox xe `~/carbb`; venv lupa `~/.venv-tpms-tests`. Node CHỈ có trên
  Windows (không có trong WSL).
- `run_tests.sh --arm` cần
  `LD_LIBRARY_PATH=$HOME/focal-armel/root/usr/lib/x86_64-linux-gnu`
  nếu không guard readelf sẽ dừng suite ("readelf could not inspect").
- Test integration dùng chung `/tmp/v3-*`: chạy tuần tự, không song song;
  FIFO phải ở filesystem Linux (`/tmp`), không phải thư mục mount từ Windows.
- WSL hay dọn `/tmp` giữa các lần gọi — để artefact ở `$HOME`.
- **Không push khi chủ repo chưa đồng ý.** Sau khi vá: commit vào nhánh
  `review/multi-brand-data-validity` (hoặc gộp nhanh vào `multi-brand`), chủ
  repo quyết định push và tạo tag. Tag `v0.9.10`–`v0.9.13` hiện vẫn chỉ local.
