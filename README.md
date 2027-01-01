# AVOPS2

Trình giả lập PlayStation 2 chúng tôi đang viết bằng C++17, giao diện Qt 6.

v0.1 (EXPERIMENT) · In Development – Not Released

> **Lưu ý về mức độ kiểm chứng:** Đây là kết quả tự thử nghiệm do nhóm phát triển ghi nhận trên bản source được đăng trong repository GitHub này. AVOPS2 vẫn là phần mềm thử nghiệm, chưa phải bản phát hành ổn định; kết quả có thể thay đổi theo cảnh trong game và cấu hình máy.

## Đang tới đâu rồi

Trong lần kiểm thử trên Windows 11 với CPU Intel Core i3-N305 và đồ họa tích hợp Intel UHD, cả ba tựa game GTA III, GTA Vice City và GTA San Andreas đều đã vào được gameplay. Theo kết quả đo của nhà phát triển, tốc độ trung bình nằm khoảng **12–14 FPS**; ở những cảnh nhẹ, FPS có thể tăng lên khoảng **20 FPS**.

| Game | Kết quả kiểm thử | Ghi chú |
|---|---|---|
| GTA III | Trung bình khoảng 12–14 FPS; cảnh nhẹ có thể đạt khoảng 20 FPS | Đã vào gameplay |
| GTA Vice City | Trung bình khoảng 12–14 FPS; cảnh nhẹ có thể đạt khoảng 20 FPS | Đã vào gameplay |
| GTA San Andreas | Trung bình khoảng 12–14 FPS; cảnh nhẹ có thể đạt khoảng 20 FPS | Đã vào gameplay |

**Cấu hình kiểm thử:** Windows 11 · Intel Core i3-N305 · Intel UHD Graphics tích hợp.

**Cách hiểu số liệu và chất lượng hình ảnh:** Đây là khoảng FPS được ghi nhận trong quá trình tự thử nghiệm, không phải kết quả benchmark độc lập hay cam kết FPS cố định. Tốc độ thay đổi theo khu vực, hiệu ứng, thiết lập và tình trạng tải của hệ thống. Dù cả ba game đã vào được gameplay, chất lượng hình ảnh vẫn chưa ổn định: còn hiện tượng rách/vỡ nét font chữ, lỗi hiển thị ký tự và nhiều lỗi đồ họa khác. Khung hình thấp cũng có thể khiến chuyển động khựng và âm thanh giật. Vì vậy, kết quả vào được gameplay không đồng nghĩa các game đã chạy hoàn chỉnh hoặc không còn lỗi.

### FIFA 13 (SLES-55665): sửa ngắt VIF1

**Trạng thái:** đã sửa trong mã nguồn, **chưa xác nhận với game**. Lần thử trước khi sửa chỉ thấy màn hình khởi động của Sony/EA, chưa vào được gameplay.

- **Triệu chứng:** game báo nội bộ `Texture DMA chain did not terminate`, rồi giả lập ghi lỗi EE `BadVAddr=24030013` và treo.
- **Nguyên nhân:** AVOPS2 bỏ qua bit ngắt (bit 31) của VIFcode. FIFA 13 chờ đủ ngắt VIF1 và ngắt DMA kênh 2 mới chạy tiếp chuỗi nạp texture.
- **Đã sửa:** phát ngắt VIF (`INTC 4/5`), tạm dừng VIF và DMA của nó, chạy tiếp khi game ghi `FBRST.STC`; thêm `VIF_STAT` (INT/VIS) và `VIF_ERR`.
- **Đã kiểm tra:** build trên Linux (g++ 13, không Qt, không Vulkan); `ctest` 7 bài đạt, `gs_vulkan` bị bỏ qua.
- **Chưa kiểm tra:** bản Windows, FIFA 13, và chạy lại GTA III, Vice City, San Andreas (dùng chung đường VIF/DMA này).
- **Giới hạn:** DMA dừng ngay khi VIF dừng (chưa mô phỏng FIFO 16 qword); `STP` và `FBK` chưa hỗ trợ.

### Gran Turismo 4: thêm bộ điều khiển USB (OHCI) của IOP

**Trạng thái:** đã sửa trong mã nguồn, **chưa xác nhận với game**. Lần thử trước khi sửa dừng ở màn hình đen sau dòng bản quyền.

- **Nguyên nhân (theo phân tích dump):** thanh ghi OHCI (`1F801600h`) chỉ được giả lập như ô nhớ, nên bit reset không tự xóa, `USBD.IRX` khởi tạo thất bại và để lại một thread chiếm CPU của IOP.
- **Đã sửa:** mô phỏng các thanh ghi OHCI tối thiểu với 2 cổng trống; bit reset tự về 0.
- **Đã kiểm tra:** unit test cho thanh ghi; `ctest` 7 bài đạt, `gs_vulkan` bị bỏ qua (Linux, không Qt, không Vulkan).
- **Chưa kiểm tra:** bản Windows và GT4.
- **Giới hạn:** không có thiết bị USB, ngắt USB hay bộ đếm khung.

### Phần đã làm được

EE và VU1 đều có JIT, GS phần mềm có thêm JIT AVX2, IPU giải mã được video MPEG-1/2, SPU2 đã phát tiếng, giao diện đã chuyển sang Qt 6. GS Vulkan cũng đã có nhưng mới ở mức thử nghiệm.

Đo bằng các bài test tổng hợp trên Linux (máy 1 nhân), JIT của EE nhanh hơn interpreter khoảng 4,5 đến 5,6 lần, JIT của VU1 khoảng 6 lần, còn JIT của GS nhanh hơn bản C++ từ 2 đến 4 lần ở nhiều kiểu vẽ. Đây là số đo từng phần, không phải FPS trong game.

### Phần còn lỗi

- Tốc độ giả lập còn hạn chế, đây là vấn đề lớn nhất.
- Âm thanh giật, rè vì giả lập không chạy kịp.
- **Lỗi font và hiển thị chữ:** chữ/ký tự có thể bị rách, vỡ nét hoặc hiển thị không chính xác. Nguyên nhân chưa được xác định; hiện mới là giả thuyết có thể liên quan đến bảng màu CLUT hoặc cách làm tròn tọa độ texture, chưa phải kết luận đã kiểm chứng.
- **Các lỗi đồ họa khác:** vẫn còn nhiều lỗi hiển thị trong game và cần tiếp tục kiểm tra, sửa theo từng trường hợp.

Chưa có bản tải sẵn, muốn dùng thì bạn tự build từ mã nguồn.

## Cần có gì

- CPU x86-64. Có SSE4.1 thì chạy được JIT của VU1, có AVX2 thì GS nhanh hơn.
- Windows 64-bit, Visual Studio 2022, CMake, Ninja, Windows SDK.
- Qt 6 (Widgets, Multimedia) bản MSVC 64-bit.
- Vulkan SDK và card hỗ trợ Vulkan 1.1, nếu muốn thử GS Vulkan.
- File BIOS PS2 4 MB lấy từ máy của bạn.

## Build

Cài Visual Studio 2022 với mục "Desktop development with C++", rồi cài Qt 6 (nhớ chọn thêm Qt Multimedia). Vulkan SDK thì tùy.

Tải mã nguồn:

```cmd
git clone https://github.com/khanhthin90-pixel/AVOPS2.git AVOPS2
cd AVOPS2
```

Nhanh nhất là chạy `chay.bat`. Nó tự tìm công cụ có sẵn trên máy, build rồi mở giả lập. Nếu lỗi thì xem `chay_log.txt`.

Muốn build tay thì mở "x64 Native Tools Command Prompt for VS 2022", sửa đường dẫn Qt cho đúng máy bạn:

```cmd
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=C:\Qt\6.x.x\msvc2022_64
cmake --build build --parallel
set PATH=C:\Qt\6.x.x\msvc2022_64\bin;%PATH%
ctest --test-dir build --output-on-failure
windeployqt --release --compiler-runtime build\AVOPS2.exe
build\AVOPS2.exe
```

Không thấy file `AVOPS2.exe` thì thường là do CMake không tìm ra Qt. `build_pgo.bat` dùng để build bản tối ưu theo cách bạn chơi.

## Chạy game

Để file BIOS cạnh `AVOPS2.exe`, hoặc vào menu chọn BIOS. Sau đó bấm Ctrl+O hay kéo thả file `.iso`, `.bin`, `.cue` vào cửa sổ. File `.cue` có thể gồm nhiều file và nhiều track; mọi file ghi trong đó phải có đủ. Mặc định máy boot đầy đủ: BIOS PS2 tự nhận đĩa và tự chạy. Nếu một game không lên, thử bật "Khởi động nhanh đĩa" trong menu. Cài đặt hệ thống đổi trong BIOS chưa được lưu ra file. Đĩa PS1 mới ở giai đoạn thử nghiệm (cần BIOS của máy SCPH-75000 trở lên): BIOS gọi được trình chạy PS1 và chip hình đã vẽ được, nhưng **chưa có ổ đĩa kiểu PS1 nên game chưa chạy**. CHD, CSO chưa đọc được. Nếu game đứng ở đoạn phim, bật "Bỏ qua video".

Muốn dùng Vulkan thì chạy `chay_vulkan.bat`.

## Tháp ở màn hình khởi động

BIOS PS2 chỉ dựng các khối tháp khi máy đã có lịch sử chơi game. Bật "Đủ tháp khi khởi động" trong menu Giả lập rồi bấm F5 để BIOS dựng đủ trường tháp. Hiện chỉ hỗ trợ BIOS v2.30. Thuật toán tham khảo [aap/osdbits](https://github.com/aap/osdbits).

## Phím

| Tay cầm PS2 | Bàn phím |
|---|---|
| D-pad | Mũi tên |
| X, O, Vuông, Tam giác | Z, X, A, S |
| L1, R1, L2, R2 | Q, W, E, R |
| L3, R3 | C, V |
| Start, Select | Enter, Backspace |
| Cần trái | I J K L |
| Cần phải | Numpad 8 4 5 6 |

Tay cầm XInput cắm vào là dùng được.

F2 tạm dừng, F3 xem log, F4 giới hạn tốc độ, F5 khởi động lại, F6 đổi số luồng GS, F7 flag hack VU1, F8 và Shift+F8 bật tắt JIT của EE và VU1, F9 ghi lại khung hình để soi lỗi, F11 toàn màn hình, F12 chụp ảnh, Ctrl+M bật tắt tiếng.

Game chậm thì thử bấm F6, mặc định luồng GS đang tắt.

## Bên trong

- EE: interpreter và JIT x64 (`ee.cpp`, `jit.cpp`).
- IOP: interpreter R3000A (`iop.cpp`).
- DMA, SIF, timer, tay cầm: `bus.cpp`.
- GS: vẽ bằng CPU, có JIT AVX2, thêm bản Vulkan thử nghiệm (`gs.cpp`, `gs_jit.cpp`, `vk/`).
- VU0 chạy interpreter, VU1 có JIT (`vu.cpp`, `vu_jit.inl`).
- IPU giải mã MPEG-1/2 (`ipu.cpp`).
- SPU2 (`spu2.cpp`), CDVD (`cdvd.cpp`).
- Giao diện: `src/qt` và `src/app`.

Gặp lỗi lạ, thử tắt JIT (F8, Shift+F8) xem còn bị không.

## Dự kiến sẽ sửa

### Tăng hiệu năng

Đây là việc chúng tôi ưu tiên trước.

**GS** đang là phần ngốn thời gian nhất, nên làm trước:

- Cho JIT vẽ được cả khung hình và Z 16-bit, hiện hai loại này vẫn chạy bằng C++.
- Tối ưu các hình nhỏ. Hình dưới 40 pixel chưa được hưởng gì từ JIT.
- Đo lại vẽ đa luồng trên máy nhiều nhân, nếu có lợi thì bật mặc định thay vì phải bấm F6.
- Cải thiện texture cache để đỡ phải giải mã lại.
- Làm tiếp Vulkan, chuyển bớt những thứ CPU còn phải vẽ sang GPU và thử trên card thật.

**VU** là việc kế tiếp:

- Viết JIT cho VU0, giờ vẫn chạy interpreter.
- Tối ưu thêm mã sinh ra của VU1 và phần gửi dữ liệu qua XGKICK.

**EE và phần còn lại:**

- Dịch thẳng thêm nhiều lệnh trong JIT, bớt gọi ngược về C++.
- Giảm chi phí đọc ghi bộ nhớ và DMA.
- Dùng build PGO để ép thêm tốc độ từ trình biên dịch.

Sau mỗi đợt tối ưu chúng tôi sẽ đo lại cả ba game ở cùng một đoạn để biết có nhanh hơn thật không. F9 có ghi thời gian của VU0, VU1 và XGKICK, dùng để tìm chỗ nghẽn.

### Sửa lỗi

- Lỗi rách chữ: chụp F9 đúng khung bị lỗi rồi phát lại để tìm lệnh vẽ sai.
- Âm thanh: đã thêm phần kéo giãn tiếng để đỡ đứt khi game chạy chậm, còn phải build và thử với game. Sau đó làm reverb.
- Các lỗi đồ họa còn lại: xử lý dần theo từng game, bổ sung mipmap.

### Tính năng còn thiếu

Thẻ nhớ (để lưu game), rung, tay cầm thứ hai, timing sát máy thật hơn cho DMA, CDVD và IPU.

## Báo lỗi

Mở Issue, ghi tên game, máy của bạn (CPU, GPU, Windows), làm gì thì bị, có bật Vulkan hay không, kèm ảnh chụp. Đừng gửi BIOS, ISO hay các file `avops2_*.bin` lên.

## Giấy phép và nguồn gốc mã

Repository hiện có file [LICENSE](LICENSE) chứa văn bản MIT. **Tuy nhiên, MIT chưa được xác nhận là giấy phép phù hợp cho toàn bộ nội dung repository.** Việc kiểm tra nguồn gốc mã, bảng dữ liệu và thành phần tham khảo vẫn đang tiến hành.

Đợt rà soát ngày 26-12-2026 đã bổ sung đối chiếu văn bản/token giữa các tệp EE, VU/VIF, VU JIT, GS, SPU2 và IPU với PCSX2. Chưa phát hiện đoạn triển khai dài trùng nguyên văn trong các cặp đã thử; có các bảng/hằng số chung như Zig-zag MPEG và VIF UNPACK cần ghi nguồn. Đây chỉ là sàng lọc văn bản, không loại trừ mã được viết lại hoặc tác phẩm phái sinh. Nguồn gốc từng bảng VLC vẫn cần truy nguyên.

Xem **[LICENSE_AUDIT.md](LICENSE_AUDIT.md)** để biết phạm vi đã kiểm tra, các điểm cần truy nguyên và việc còn phải làm. Lưu ý: việc repository được công khai không đồng nghĩa toàn bộ nội dung đã được xác nhận có thể phát hành theo MIT.

## Tham khảo

- [ps2tek](https://israpps.github.io/ps2tek/)
- [PCSX2](https://github.com/PCSX2/pcsx2), xem để hiểu phần cứng hoạt động ra sao
- ISO/IEC 13818-2 cho phần MPEG-2

Lịch sử thay đổi nằm trong [CHANGELOG.md](CHANGELOG.md).
