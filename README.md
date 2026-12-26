# AVOPS2

Trình giả lập PlayStation 2 chúng tôi đang viết bằng C++17, giao diện Qt 6.

v0.1 (EXPERIMENT) · In Development – Not Released

## Đang tới đâu rồi

GTA III, Vice City và San Andreas đã vào được trong game, hình khá ổn, FPS trên 10. Với chúng tôi đây là bước tiến lớn, nhưng còn xa mới gọi là chơi mượt. Khung hình thấp nên chuyển động khựng, và tiếng cũng bị kéo theo.

| Game | Tình trạng | Ghi chú |
|---|---|---|
| GTA III | Vào game, trên 10 FPS | Lỗi sọc menu đã hết |
| GTA Vice City | Vào game, trên 10 FPS | Đã qua chỗ treo ở màn "Marco's Bistro" |
| GTA San Andreas | Vào game, trên 10 FPS | Lỗi vệt chéo đã hết |

### Phần đã làm được

EE và VU1 đều có JIT, GS phần mềm có thêm JIT AVX2, IPU giải mã được video MPEG-1/2, SPU2 đã phát tiếng, giao diện đã chuyển sang Qt 6. GS Vulkan cũng đã có nhưng mới ở mức thử nghiệm.

Đo bằng các bài test tổng hợp trên Linux (máy 1 nhân), JIT của EE nhanh hơn interpreter khoảng 4,5 đến 5,6 lần, JIT của VU1 khoảng 6 lần, còn JIT của GS nhanh hơn bản C++ từ 2 đến 4 lần ở nhiều kiểu vẽ. Đây là số đo từng phần, không phải FPS trong game.

### Phần còn lỗi

- Tốc độ giả lập còn hạn chế, đây là vấn đề lớn nhất.
- Âm thanh giật, rè vì giả lập không chạy kịp.
- Chữ (font) bị rách. Chúng tôi chưa tìm ra nguyên nhân, đang nghi phần bảng màu CLUT hoặc cách làm tròn tọa độ texture.
- Vẫn còn vài lỗi đồ họa khác.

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
git clone <URL-repository> AVOPS2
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

Để file BIOS cạnh `AVOPS2.exe`, hoặc vào menu chọn BIOS. Sau đó bấm Ctrl+O hay kéo thả file `.iso`, `.bin`, `.cue` vào cửa sổ. Đĩa PS1, CHD, CSO chưa đọc được. Nếu game đứng ở đoạn phim, bật "Bỏ qua video".

Muốn dùng Vulkan thì chạy `chay_vulkan.bat`.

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

## Giấy phép

AVOPS2 phát hành theo giấy phép MIT, xem file [LICENSE](LICENSE).

## Tham khảo

- [ps2tek](https://israpps.github.io/ps2tek/)
- [PCSX2](https://github.com/PCSX2/pcsx2), xem để hiểu phần cứng hoạt động ra sao
- ISO/IEC 13818-2 cho phần MPEG-2

Lịch sử thay đổi nằm trong [CHANGELOG.md](CHANGELOG.md).
