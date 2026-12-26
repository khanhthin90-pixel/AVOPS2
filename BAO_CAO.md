# Báo cáo kiểm tra AVOPS2 (bản v48_vulkan, 2026-12-26)

## Phạm vi và giới hạn
- **Đã đọc:** README, CMakeLists, `ipu.hpp` và phần lớn `ipu.cpp`, `cdvd.cpp`, `iop.cpp`, `main.cpp`, các benchmark, `headless.cpp`, phần chính của `chay.bat`.
- **Chỉ biên dịch, chạy test, tìm kiếm theo từ khóa (chưa review từng dòng):** `ee.cpp`, `bus.cpp`, `gs.cpp`, `gs_jit.cpp`, `jit.cpp`, `vu.cpp`, `vu_jit.inl`, `spu2.cpp`, shader, `vk/`, phần lớn giao diện và test. Yêu cầu "đọc toàn bộ" **chưa hoàn thành**.
- Không có BIOS, game, Windows, GPU thật. Không có Git history.

## A. Tổng quan
Giai đoạn thử nghiệm: lõi khá đầy đủ, chưa sẵn sàng gọi là chơi được.

## B. Thay đổi
Không thể so sánh mã với bản trước nên không lập danh sách file thêm/sửa/xóa. Theo ghi chú trong README (chưa đối chiếu): v43 chuyển sang Qt 6, bỏ giao diện Win32; v44 sửa sọc menu GTA III; v45 JIT GS; v46 IPU; sau đó thêm GS Vulkan. Không phát hiện lỗi mới qua các test đã chạy; điều đó không chứng minh là không có.

README cũ lỗi thời: ghi 0.26, ghi chưa thử game, chưa có fog / chép VRAM / analog / lưu cài đặt (mã hiện có xử lý các phần này).

## C. Khả năng chơi game
GTA III, Vice City, San Andreas: vào được gameplay theo ghi nhận trước đó của người phát triển; chưa kiểm chứng trên v48. **Chưa game nào được xác nhận chơi ổn định.** FIFA 13: không tìm thấy dữ liệu log hay kết quả trong mã nguồn.

**IPU:** đủ 10 mã lệnh, có DMA kênh 3/4, test `ipu` đạt. Giải mã tức thời, không mô phỏng timing. **Chưa xác định được** IPU có giúp video trong game tốt hơn không vì chưa chạy game.

## D. Hiệu năng (không phải FPS game)
Môi trường: Linux Ubuntu 24.04, Xeon 2.10 GHz ảo, 1 nhân, GCC 13.3, Release + LTO. Công cụ: `ee_bench 1000000`, `bench 0` (chạy 3 lần, chênh không đáng kể).

| EE (MIPS) | Interpreter | JIT |
|---|---|---|
| Số nguyên | 135 | 762 |
| Đọc/ghi RAM | 118 | 532 |
| Rẽ nhánh | 133 | 720 |
| Gọi hàm | 133 | 707 |
| FPU | 107 | 523 |
| MMI | 107 | 556 |

VU1: interpreter 71,8 triệu cặp lệnh/s; JIT khoảng 440 (cùng checksum).

| GS (ms/khung tổng hợp) | C++ | JIT |
|---|---|---|
| Tam giác 16px | 13,2 | 5,5 |
| Tam giác 64px | 12,3 | 3,6 |
| Sprite 32px | 9,3 | 2,3 |
| Texture 32-bit | 12,0 | 4,1 |
| Khung 16-bit | 13,2 | 13,0 (không JIT) |
| Tam giác 4px | 18,0 | 18,1 (không JIT) |

Chưa đo: CPU usage, đa luồng GS (máy 1 nhân), Vulkan (chỉ có llvmpipe chạy bằng CPU, số đo không đại diện).

## E. Còn thiếu
Thẻ nhớ, reverb, mipmap, rung, timing DMA/CDVD/IPU.

## F. Build và test
| Kiểm tra | Kết quả |
|---|---|
| Linux Release (Qt 6.4, Vulkan) | Thành công, 2 cảnh báo `-Wformat-security` (`ee.cpp:93`, `bus.cpp:826`) |
| `ctest` | **7/7 đạt** (unit, jit, vu_jit, session, gs_jit, ipu, gs_vulkan trên llvmpipe) |
| `jit` | So sánh được 1920/3000 chương trình; phần còn lại bị bỏ qua theo thiết kế test |
| `gs_vulkan` | 600 ca, 0 sai, 1 ca lệch 1 đơn vị |
| Giao diện Qt (offscreen) | Mở và còn chạy sau 6 giây; không thử thao tác |
| ASan/UBSan | `ipu_test`, `session_test`, `gs_jit_diff` không báo lỗi. `unit`, `vu_diff` **không chạy xong** trong giới hạn thời gian; `jit_diff` chưa chạy |
| Cross-build MinGW (không Qt, không Vulkan) | Biên dịch thành công; **không chạy** file .exe |
| **Windows MSVC** | **Chưa thực hiện** |

## G. README
Đã viết lại đủ 20 mục. Cần xác minh: các bước build MSVC, bảng game, URL repository.

## H. Trước khi công bố GitHub
1. Chọn LICENSE. Ghi chú trong mã nói chỉ tham khảo PCSX2, không chép mã; nên tự rà lại (đặc biệt bảng dữ liệu) vì PCSX2 dùng GPL. Tôi chưa đối chiếu mã.
2. Build và `ctest` trên Windows bằng MSVC.
3. Đã thêm `.gitignore` chặn BIOS, ISO, dump. Vẫn nên kiểm `git status` trước khi commit. Lưu ý mẫu `*.bin`, `*.png` chặn mọi file cùng đuôi.
4. `chay.bat` có đường dẫn Visual Studio 18 ghi cứng ở đầu danh sách dò CMake (vô hại nếu không tồn tại).
5. Sửa 2 cảnh báo format.
6. Kiểm thử lại ba game và ghi FPS.

Không sửa mã nguồn C++ nào trong đợt này.
