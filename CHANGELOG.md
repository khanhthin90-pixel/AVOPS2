# Lịch sử thay đổi

Các mục cũ giữ nguyên như ghi chép lúc làm.

## Đủ tháp ở màn hình khởi động BIOS (2027-01-01)

- Mục mới trong menu Giả lập: "Đủ tháp khi khởi động" (mặc định tắt, lưu trong `avops2.ini`, áp dụng từ lần boot sau); `headless` thêm tham số `towers`.
- Các tháp là lịch sử khởi động (21 bản ghi 22 byte ở `001F0138`). Khi OSDSYS vào hàm dựng tháp (`0021D428`), AVOPS2 cho nó mượn một lịch sử đủ 126 ô; khi hàm trả về (`0021629C`) thì đặt lại byte cũ. BIOS tự dựng và vẽ tháp, mã BIOS không bị sửa.
- Bản ghi có sẵn giữ tên, số lần chạy và ô mới nhất, chỉ được bật thêm đủ 6 ô.
- Chỉ nhận đúng OSDSYS của BIOS v2.30: sai một trong các lệnh đối chiếu thì không đụng vào RAM.
- Đã kiểm tra với BIOS v2.30 (20080220), Linux: 126/126 ô với JIT, interpreter và sau reset; lịch sử trong RAM trở về như cũ; khung 720 (menu) và VRAM giống hệt khi tắt; đĩa PS2 thử vẫn boot. Test mới `towers` (không cần BIOS).
- Đoạn mở đầu nặng hơn: 300 khung đầu, GS vẽ bằng CPU, 1 nhân, 28,9 -> 24,1 FPS.
- Chưa kiểm tra: BIOS đời khác, bản Windows, GS Vulkan, so với máy thật. AVOPS2 chưa giả lập thẻ nhớ nên trường hợp có lịch sử thật mới chỉ thử bằng unit test.

## JIT EE: lệnh VU0 phát thẳng ra x64, đường chậm của đọc/ghi RAM tách khỏi block (2027-01-01)

- Lệnh VU0 macro add/sub/mul/madd/msub/max/min (kèm cờ MAC/status) và QMFC2/QMTC2 được JIT phát bằng SSE2, không còn gọi `cop2_op`. Chỉ dùng xmm0-xmm5.
- Nhánh hiếm của lệnh đọc/ghi (kernel segment, scratchpad, I/O) nằm sau block; đường thường chạy thẳng.
- `jit_diff` sinh thêm lệnh COP2 và so thêm ACC, thanh ghi điều khiển VU0. `ee_bench` thêm bài "VU0 macro".
- Đã kiểm tra trên Linux (g++ 13): `jit_diff` 15000 chương trình; bản ABI Windows (`AVOPS2_TEST_MSABI`) 10000; `ctest` 10 bài đạt, 3 bài Vulkan bỏ qua.
- `ee_bench`, trung vị 5 lần (MIPS): VU0 209 -> 399, đọc/ghi RAM 879 -> 1318, FPU 833 -> 1021.
- System Configuration (BIOS v2.30, GS vẽ bằng CPU, 600 khung, 8 lần mỗi bản): thời gian EE giảm khoảng 9%, FPS trung vị 32,6 -> 33,4 (nằm trong độ nhiễu). Hash hình, RAM, VRAM giống bản trước. GS chiếm khoảng 71% thời gian ở màn hình này.
- Chưa kiểm tra: build MSVC, Windows thật, GS Vulkan, game thật.

## GS Vulkan: đỡ giật ở đoạn logo PlayStation 2 (2027-01-01)

- **Nguyên nhân:** ở logo PS2, BIOS chép màn hình bằng sprite khai báo texture 1024x1024. GS Vulkan tính cả texture khai báo nên tưởng texture trùng vùng đang vẽ, đẩy các sprite này về CPU (trong một đoạn 10 khung đo được 668 lần, khoảng 67 mỗi khung); mỗi lần như vậy CPU phải chờ GPU.
- Nay sprite chỉ tính đúng các texel được lấy mẫu; hình khác dùng khung bao tọa độ texture. Đường vẽ bù bằng CPU dùng cùng cách tính.
- Rào chắn (barrier) giữa các pass trong compute shader chỉ còn chờ đúng phần cần, đỡ xả cache trên GPU Intel tích hợp.
- `gs_vk_diff copy` (test `gs_vulkan_copy`): so sprite chép màn hình ngẫu nhiên giữa CPU và Vulkan.
- Đã kiểm tra trên Linux với Vulkan phần mềm (lavapipe): `ctest` 13 bài đạt; boot BIOS v2.30 với đĩa thử 520 khung: 1393 hình vẽ bù bằng CPU còn 0, số batch 839 còn 546, 14 ảnh chụp và VRAM cuối giống hệt trước khi sửa.
- **Chưa đo FPS trên GPU thật** (i3-N305 / Intel UHD).
- Đã biết, chưa sửa (có từ trước): bộ vẽ CPU có thể cho hình khác nhau giữa các lần chạy khi một sprite lấy mẫu vượt kích thước texture khai báo, lấn vào chính vùng đang vẽ.

## Boot đầy đủ mặc định: BIOS tự nhận đĩa và tự chạy (2027-01-01)

- **Fast boot tắt mặc định** (lõi, giao diện Qt, `headless`). BIOS chạy như máy thật: menu hệ thống tự dò đĩa, PS2 đi qua `PS2LOGO`, PS1 đi vào `PS1DRV` với tham số do BIOS truyền. Mục "Khởi động nhanh đĩa" vẫn còn trong menu; `headless` thêm tham số `fast`.
- Bộ nhớ cài đặt (NVRAM, lệnh S `0x40`–`0x43`): khởi đầu là máy đã cài đặt xong (ngôn ngữ theo vùng BIOS) nên BIOS không dừng ở màn hình chọn ngôn ngữ. Thay đổi trong System Configuration giữ qua reset và đổi đĩa, **chưa lưu ra file**: tắt chương trình là mất.
- Khóa đĩa (lệnh N `0x0C`, thanh ghi `0x1F402020`–`0x38`) tính từ số serial trong tên file boot. Thiếu nó BIOS báo "Please insert a PlayStation or PlayStation 2 format disc". Định dạng vùng cài đặt và công thức khóa theo hành vi được ghi lại trong PCSX2, viết lại.
- `tests/make_test_disc.py dvd` tạo đĩa thử bố cục DVD (bảng đường dẫn ở sector 257). Đĩa bố cục CD kéo dài quá 700 MB không mở được file, kể cả ở bản gốc với fast boot.
- Đã kiểm tra với BIOS v2.30 (20080220), Linux: đĩa thử PS2 dạng CD và DVD tự chạy không cần bấm nút; đĩa thử PS1 được BIOS đưa vào `PS1DRV`; không có đĩa thì vào menu Browser.
- Xóa các file trang web (`index.html`, `games/`, `robots.txt`, `sitemap.xml`) khỏi mã nguồn.
- Chưa kiểm tra: đĩa và game thật (game lạ có thể bị `PS2LOGO` hoặc khóa đĩa chặn; khi đó bật lại khởi động nhanh), BIOS đời khác, Windows.

## Tương thích PS1, giai đoạn 3: hình (GPU qua PS1DRV) (2026-12-31)

- `src/pgpu.cpp` làm phần việc của Deckard ở phía GPU: hàng đợi GP0/GP1 ở EE `0x1CB40000`, GPUSTAT, IOP DMA kênh 2 (block và linked list), chuyển dữ liệu qua SIF2.
- GS đọc ngược VRAM về bộ nhớ (chỉ ở chế độ PS1).
- `headless exe=FILE` nạp một PS-X EXE thay cho shell của BIOS PS1. `tests/make_ps1_gpu_test.py` tạo chương trình thử GPU.
- Đã kiểm tra với BIOS v2.30 và chương trình thử tự viết: hình đúng, đọc ngược VRAM khớp.
- **Chưa có:** ổ CD kiểu PS1 (logo khởi động và game chưa chạy), GTE, tay cầm, thẻ nhớ, âm thanh PS1.

## Tương thích PS1, giai đoạn 2: BIOS PS1 (TBIN) khởi động được (2026-12-30)

- Khi PS1DRV bật bit 19 của SBUS `F240`, IOP khởi động lại ở chế độ PS1: `0x1F801450` có bit 3, xung 33,8688 MHz (147 chu kỳ IOP cho 1280 chu kỳ EE), timer đếm dòng quét theo xung mới, lệnh ổ đĩa PS2 đang dở bị hủy, SPU2 bị reset. Mã reset trong BIOS thấy bit này và nhảy vào TBIN.
- Chữ mà kernel PS1 in ra hiện trong log với tiền tố `[PS1]`.
- Fast boot với đĩa PS1 chạy `rom0:PS1DRV`. Giao diện hiện cảnh báo khi mở đĩa PS1.
- Đã kiểm tra với BIOS v2.30 (20080220) và đĩa PS1 tự tạo (`tests/make_ps1_disc.py`), cả fast boot lẫn qua menu BIOS: TBIN in `System ROM Version 5.0` rồi chờ ổ CD kiểu PS1.
- Đã kiểm tra: `ctest` 10 bài đạt (thêm bài `ps1`, không cần BIOS), 2 bài Vulkan bị bỏ qua. Ba lần chạy đường PS2 với BIOS cho log và khung hình cuối giống hệt bản gốc.
- **Chưa có:** hình (hàng đợi GPU, GPUSTAT, DMA, SIF2), ổ CD kiểu PS1, GTE, tay cầm và thẻ nhớ, âm thanh PS1. Fast boot chưa truyền tham số cho PS1DRV, nên cờ tương thích theo game chưa được chọn.
- Chưa kiểm tra: đĩa và game thật, BIOS đời khác, chạy trên Windows.

## Tương thích PS1, giai đoạn 1: nhận đĩa và đọc sector thô (2026-12-30)

- Phần đọc ảnh đĩa chuyển sang `src/disc.cpp`. `.cue` đọc đủ nhiều `FILE` và `TRACK` (MODE1/2048, MODE1/2352, MODE2/2336, MODE2/2352, AUDIO), `INDEX 00/01`, `PREGAP`, `POSTGAP`; LBA 0 là `INDEX 01` của track 1.
- `Disc::read_raw` trả về cả sector 2352 byte. Với `.iso` hoặc MODE2/2336, sync, header (và subheader) được dựng lại, EDC/ECC để bằng 0.
- Nhận diện PS1: `SYSTEM.CNF` có `BOOT =`, hoặc không có dòng đó nhưng có `PSX.EXE`. Loại đĩa 0x10, có track audio là 0x11. Khi mở đĩa PS1, AVOPS2 báo đã nhận diện và **chưa chạy** game.
- Thay đổi cần lưu ý: trước đây `.cue` chỉ đọc file đầu tiên; nay thiếu một file trong `.cue` hoặc file âm thanh không phải `BINARY` (WAVE, MP3) sẽ báo lỗi.
- Đã kiểm tra: test `disc` mới với đĩa tự tạo; `ctest` 9 bài đạt, 2 bài Vulkan bị bỏ qua (Linux, không Qt); ảnh đĩa PS2 tự tạo cho kết quả giống hệt mã cũ.
- Chưa kiểm tra: đĩa PS1 hoặc PS2 thật, đĩa do công cụ khác tạo ra, chạy trên Windows.

## GS vẽ bằng CPU: giải mã texture nhanh hơn (2026-12-29)

- Texture trong cache chia thành ô 32×32, chỉ giải mã ô mà hình đang vẽ có thể đọc. BIOS vẽ hiệu ứng bằng nhiều dải nhỏ nên trước đây giải mã cả texture lặp đi lặp lại.
- PSMCT32/24 và PSMZ32/24 giải mã theo khối 8×8 bằng SSE2.
- Sửa lỗi có sẵn trong phép tính vùng texture: khi tọa độ vượt giới hạn và đang dùng region clamp lớn hơn kích thước texture, vùng bị cắt theo kích thước khai báo (ảnh hưởng cả đường feedback).
- `gs_jit_diff` thêm PSMZ32, texel đen (TEXA.AEM) và test `gs_jit_region` cho lỗi trên.
- Đo với BIOS SCPH-70012, GS vẽ bằng CPU, Linux 1 nhân, 1200 khung, xen kẽ 6 lần mỗi bản: CPU-time trung vị 24,4 s → 20,3 s (giảm 17%). Hash VRAM và khung hình giống hệt bản trước ở 48 mốc trong 2400 khung.
- Chưa đo: Windows/MinGW, game thật, GPU thật. Ở chế độ Vulkan phần này chỉ chạy cho hình phải vẽ bù bằng CPU, nên lợi ích có thể không đáng kể.

## Đo thời gian CPU và PGO cho MinGW (2026-12-28)

- Thanh trạng thái có thêm `EE~ IOP~ SPU~`: phần trăm thời gian mỗi khung, ước lượng bằng cách lấy mẫu 1/61 số lát 64 chu kỳ. `EE` gồm cả IPU; phần còn lại so với 100% là DMA, timer và vòng lặp.
- `build_pgo.bat` dùng được với MinGW (trước đây chỉ MSVC). Cờ `-fprofile-use -fprofile-partial-training`.
- Đo trên Linux (GCC, 1 nhân, tải giả lập, huấn luyện bằng chính tải đo): vòng khung hình nhanh hơn 8–13%, interpreter EE khoảng +20%, vài phép đo tam giác nhỏ của GS chậm hơn tới 15%, checksum không đổi. Huấn luyện bằng unit test thì gần như không lợi.
- Chưa kiểm tra: MinGW trên Windows, game thật.

## Hình rung do ghép field sai (Gran Turismo 4, 2026-12-27)

- Triệu chứng: sau bản sửa sọc ngang, hình rung lên xuống.
- Nguyên nhân: GT4 đánh dấu hai field bằng độ lệch `XYOFFSET` 4/16 và 12/16. AVOPS2 coi mọi độ lệch khác 0 là field lẻ, nên hai field bị đặt cùng một vị trí. Đây cũng là lý do các dòng chẵn không bao giờ được vẽ lại.
- Sửa: dưới 8/16 là field chẵn, từ 8/16 là field lẻ; chỉ các lệnh có texture, tính theo diện tích, mới quyết định (chữ và lệnh xóa của GT4 luôn ở 8/16).
- Chưa kiểm tra: chạy GT4 và các game khác trên Windows.

## Sọc ngang và bóng màn hình cũ (Gran Turismo 4, 2026-12-27)

- Triệu chứng (ảnh chụp F9 ở màn chọn xe): một nửa số dòng là hình hiện tại, nửa còn lại là màn "Car Selection" trước đó.
- Nguyên nhân (`Gs::render`): dòng của field kia được giữ lại hễ các dòng field hiện tại đứng yên. Khi game không đổi field, hoặc màn hình mờ dần từng nấc nhỏ, các dòng cũ không bao giờ được thay.
- Sửa: chỉ ghép hai field khi dòng kia đúng là hình ngay trước đó; nếu không thì nội suy từ field hiện tại.
- Đánh đổi: khi game lặp cùng một field, độ nét dọc chỉ còn 224 dòng.
- Chưa kiểm tra: chạy GT4 và các game khác trên Windows.

## Gran Turismo 4: màn hình đen sau khi bấm Start (2026-12-27)

- Nguyên nhân: lệnh `DI` của EE có hiệu lực ngay, trong khi trên máy thật trễ một lệnh. `ExecPS2` trong BIOS làm `di; mfc0 k0, Status; ...; mtc0; eret`, nên chương trình mới chạy với ngắt bị tắt. `StartThread` của libkernel từ chối luồng phụ `iWakeupThread`, lệnh tự đánh thức bị mất và luồng giải mã video ngủ mãi.
- Sửa: `mfc0 Status` ngay sau `DI` vẫn đọc thấy `EIE` (`src/ee.cpp`). PCSX2 cũng từng sửa đúng chỗ này (PR #3172).
- Đã kiểm tra: unit test mới (hỏng nếu bỏ bản sửa); chạy kernel và `StartThread` từ RAM dump của GT4: luồng phụ xử lý hết 9 lệnh đánh thức đang chờ. `ctest` đạt, 2 bài Vulkan bị bỏ qua (Linux, không Qt).
- Chưa kiểm tra: GT4 trên Windows.

## Vulkan GS: đo đúng và bớt chờ (2026-12-27)

- Thanh trạng thái cho biết GS đang chạy Vulkan hay CPU, % thời gian chờ GPU và số hình CPU vẽ bù mỗi khung.
- CPU vẽ bù chỉ chờ đúng các trang nó đọc/ghi, không còn chờ toàn bộ GPU.
- Báo cáo F9 có thêm dòng `STAT VK` (chờ GPU theo nguyên nhân, lý do vẽ bù); `replay` chạy được bằng Vulkan (`AVOPS2_GS=vulkan`).
- `AVOPS2_VK_SIMD=8|16|32` để ép độ rộng SIMD; `do_vulkan.bat` đo các cấu hình và ghi `do_vulkan.txt`.

## Vulkan GS chạy bất đồng bộ (2026-12-27)

- GPU giữ tối đa 3 lô đang vẽ; CPU chỉ chờ khi cần đúng những trang GPU đang ghi. `AVOPS2_VK_ASYNC=0` để tắt.
- Cuối khung hình chỉ chờ vùng màn hình thực sự hiển thị (trước đây tính tới 1100 hàng nên gần như luôn chờ).
- Sửa renderer CPU cho kết quả không ổn định: không chia hàng cho nhiều luồng khi các hàng dùng chung bộ nhớ (Z chồng lên frame, vẽ rộng hơn buffer). Test `unit`, `gs_jit` đạt trở lại.
- Thêm test `gs_vulkan_async`; `gs_vk_bench` thêm tải nạp texture và tải có CPU làm việc giữa các khung.
- Chỉ kiểm tra trên llvmpipe, chưa chạy game và chưa đo trên GPU Intel.

## Khảo sát VU trên GPU (2026-12-27)

- Thêm `vu_vk_probe` (`tools/`): đo độ trễ mỗi lần gọi GPU và tốc độ một chương trình kiểu VU. Chưa có Vulkan backend cho VU0/VU1.

## Vulkan cho iGPU Intel UHD (2026-12-27)

- iGPU: buffer VRAM được map thẳng, bỏ hai lần chép qua staging (`AVOPS2_VK_UMA=0` để tắt, `=1` để ép bật).
- Shader có 16 biến thể theo tính năng (specialization constant), tạo khi dùng lần đầu.
- Thứ tự block/cột 16-bit tính bằng phép bit thay cho bảng; chỉ tính độ sâu khi cần.
- Thêm `gs_vk_bench`. Đã kiểm tra trên llvmpipe (CPU), chưa đo trên GPU Intel.

## Tối ưu hiệu năng GS (2026-12-27)

- Sprite vẽ đè lên chính texture nguồn (feedback) dùng được JIT, chỉ giải mã vùng được lấy mẫu.
- Texture lớn bị vẽ từng mảnh nhỏ được giải mã sau khi cộng dồn đủ pixel.
- JIT bỏ đọc pixel đích khi không cần; chỉ lấy 1 texel khi cả 8 pixel rơi đúng tâm texel.
- Ép inline hàm đọc texel; làm nhanh bước xuất khung hình.
- gs_jit_diff thêm ca copy 1:1 và texture lớn.

## Thêm USB OHCI tối giản (Gran Turismo 4)
- Thanh ghi OHCI của IOP (`1F801600h`) trước đây chỉ là ô nhớ, nên bit reset không tự xóa và `USBD.IRX` khởi tạo thất bại. Nay có bộ điều khiển với 2 cổng trống.
- Chưa có bộ đếm khung, ngắt hay thiết bị USB. Có unit test. Chưa thử với GT4.

## Sửa ngắt VIF (FIFA 13)
- Bit ngắt (bit 31) của VIFcode trước đây bị bỏ qua. Nay lệnh mang bit này đặt `VIFn_STAT` INT/VIS, phát INTC 4/5 và dừng VIF sau khi lệnh chạy xong (`MARK` chỉ ngắt, không dừng). `VIFn_ERR.MII` che cả hai.
- DMA VIF0/VIF1 tạm dừng giữa chừng (STR giữ nguyên) và chạy tiếp khi ghi `FBRST.STC`.
- Có unit test. Chưa thử với FIFA 13 hay game nào khác.

## Chuẩn bị v0.1
- Âm thanh được kéo giãn khi giả lập chạy chậm (`src/app/stretch.hpp`, test `stretch`). Chưa thử với game.
- Viết lại README, thêm giấy phép MIT và `.gitignore`.

## Thay đổi v44
- Sửa GS: menu GTA III bị sọc. Z của tam giác được nội suy bằng trọng số `float` nên tam giác phẳng Z = N ghi ra N−1 ở nhiều pixel, lớp 2D sau trượt phép thử Z `GEQUAL`.
- JIT VU1: chỉ so lại microprogram khi micro memory bị ghi (EE, VIF MPG, reset); kết quả lệnh upper ghi thẳng từ thanh ghi vào VF.
  Đo trên Linux bằng 121 lần gọi VU1 của một khung menu GTA III (bỏ XGKICK): khoảng 80 µs -> 47 µs. Chưa đo trên Windows hay trong lúc chơi.
- Code ghi thẳng vào `System::vu` (test, công cụ) phải đặt `vu_micro_written = true`.

## Thay đổi v45 (JIT cho rasterizer GS)
- `src/gs_jit.cpp` sinh mã AVX2 cho tam giác và sprite, 8 pixel mỗi vòng; mỗi trạng thái vẽ biên dịch một lần (cách tổ chức theo PCSX2, không chép mã). CPU không có AVX2 thì dùng C++.
- Còn dùng C++: khung 16-bit, Z 16-bit, điểm, đường, hình nhỏ hơn 40 pixel, hình tự lấy texture từ đích đang vẽ, bộ đệm chồng lên nhau.
- `Gs::set_jit(false)` để tắt khi cần so hình. `bench <luồng> nojit` đo đường C++.
- `ctest` có thêm `gs_jit`: so toàn bộ VRAM giữa C++ và JIT trên lệnh vẽ ngẫu nhiên.
- Giới hạn đã biết: tọa độ texture ngoài tầm số nguyên 32-bit có thể cho kết quả khác C++.
- Đã build và test trên Linux; biên dịch chéo MinGW được nhưng CHƯA chạy trên Windows, CHƯA build bằng MSVC, CHƯA chạy BIOS hay game.

## Thay đổi v46 (IPU: giải mã video MPEG-1/2)
- `src/ipu.cpp`: đủ 10 lệnh (BCLR, IDEC, BDEC, VDEC, FDEC, SETIQ, SETVQ, CSC, PACK, SETTH), thanh ghi CMD/CTRL/BP/TOP,
  FIFO vào/ra 8 qword. Hành vi tham khảo `pcsx2/IPU` của PCSX2 (không chép mã); bảng mã theo ISO/IEC 13818-2.
- DMA kênh 3 (IPU_FROM) và 4 (IPU_TO, normal và source chain) chỉ chuyển khi IPU nhận hoặc có dữ liệu; theo D_ENABLEW.
  Lệnh thiếu dữ liệu thì chờ rồi chạy tiếp. Giải mã xong ngay trong lần ghi thanh ghi, chưa mô phỏng timing.
- Khác PCSX2, theo chuẩn MPEG-2: ma trận lượng tử áp theo vị trí trong khối (đúng cả với alternate scan), IDEC đổi QSC
  qua bảng quantiser scale như BDEC. Giống PCSX2: không làm mismatch control, nên P-frame lệch nhẹ so với ffmpeg.
- Video nay được giải mã mặc định. Game kẹt hoặc hỏng ở đoạn phim: bật menu Giả lập > "Bỏ qua video" (cách cũ).
- `ctest` có thêm `ipu`. Đã so với ffmpeg trên Linux bằng video MPEG-1/2 tự tạo (I và P frame). CHƯA chạy trên Windows,
  CHƯA build bằng MSVC, CHƯA chạy với BIOS hay game thật.

## Thay đổi v43 (giao diện Qt 6, giai đoạn A)
- Xóa giao diện Win32 (`src/win32`). Giao diện mới ở `src/qt`, cần Qt 6 (Widgets, Multimedia); chạy `chay.bat` (tự dò Qt, Visual Studio/MinGW, CMake, Ninja trên máy; không tải, không cài gì; ghi `chay_log.txt`).
- Giả lập chạy trên luồng riêng (`src/app/session.*`); giao diện chỉ gửi lệnh và đọc bản sao.
- Có: Dashboard, Màn hình game, Performance Monitor, Debug Console, Cài đặt. Chưa có: Game Library, Debugger, GS Diagnostic Center, phân tích treo.
- Đã build và chạy test trên Linux (Qt 6.4). CHƯA build hay chạy trên Windows, CHƯA chạy với BIOS hay game thật.

## Thay đổi v42 (GTA Vice City đen màn ở "Marco's Bistro")
- Bộ đếm hiệu năng EE (MFPC/MFPS) trước đây không chạy, nên đồng hồ game đứng ở 1 ms. Nay PCR0/PCR1 tăng theo chu kỳ EE.
- Đã chạy unit, jit, vu_jit trên Linux. CHƯA chạy trên Windows, CHƯA boot lại game.

## Thay đổi v41 (GTA Vice City treo ở màn hình loading)
- Driver âm thanh `sampman` của game đo vị trí AutoDMA lúc khởi tạo và lặp mãi nếu sai. Nay SPU2 ghi vùng capture
  (đầu RAM âm thanh) và AutoDMA nạp trước từng khối 0x400 byte như PCSX2.
- Sửa bộ đếm DMA cũ còn chạy khi kênh 4/7 bị dừng rồi khởi động lại ngay.
- Báo cáo treo thêm thanh ghi IOP/DMA/SPU2, `avops2_trace.txt`, `avops2_ee.bin`.
- Đã chạy đoạn kiểm tra của driver (lấy từ dump IOP) trên Linux: đạt. CHƯA boot lại game.

## Thay đổi v40 (JIT cho VU1)
- `src/vu_jit.inl`: biên dịch lại vi chương trình VU1 sang x64. Cách tổ chức học theo microVU của PCSX2 (không chép mã): stall, độ trễ Q/P/cờ và hazard nhánh tính lúc biên dịch; khối được giữ riêng theo từng nội dung micro memory; chỉ tính cờ MAC/status khi có lệnh đọc.
- Shift+F8 (menu Giả lập) bật/tắt để so sánh. VU0 vẫn dùng interpreter. Cần SSE4.1, không có thì tự dùng interpreter.
- Ca lạ (nhánh trong delay slot, bit E trong delay slot của nhánh, opcode lạ) được trả về interpreter.
- `tests/vu_diff.cpp`: chương trình VU1 ngẫu nhiên, JIT phải khớp interpreter từng bit.
- Đã test trên Linux. CHƯA chạy trên Windows thật, CHƯA đo với game.

## Thay đổi v39 (vệt kéo chéo trong GTA San Andreas)
- Lỗi ở GS, không phải tam giác hay VU1: lệnh vẽ lấy chính khung hình làm texture (bộ lọc màu, phát sáng) đọc lại cả điểm vừa ghi. Nay đọc từ bản chụp các trang texture trước khi vẽ.
- Các lệnh đó nay chia luồng được khi an toàn.
- Kiểm chứng bằng file F9 dump của người dùng, phát lại trên Linux: hết vệt. CHƯA chạy trên Windows.

## Thay đổi v38 (cờ clip VU1, ghi khung hình)
- FCSET nay đi qua pipeline cờ như CLIP (đối chiếu VUops.cpp của PCSX2): có hiệu lực sau 4 chu kỳ và không xóa kết quả CLIP đang chờ.
- F9 ghi thêm `avops2_dump.bin` (trạng thái GS, VRAM, gói GIF, đầu vào từng lần chạy VU1). Phát lại bằng `tools/replay.cpp` (đích CMake `replay`, không build mặc định).
- Đã test trên Linux. CHƯA chạy trên Windows, CHƯA kiểm chứng với GTA San Andreas.

## Thay đổi v37 (sửa lỗi v36 chậm hơn ở lệnh VU0 macro)
- v36 thêm cờ MAC/status làm lệnh FMAC macro chậm khoảng 66%. Nay tính 4 thành phần bằng SSE2: nhanh hơn cả v35, cùng kết quả từng bit với v36.
- F9 ghi thêm: số lần gọi, số cặp lệnh và thời gian của VU0, VU1, XGKICK; các tam giác lớn hơn màn hình (dòng BIG).
- Đo trên Linux (GCC). CHƯA đo trên Windows.

## Thay đổi sau v35 (hình bị kéo dãn, VU1)
- XGKICK gửi gói trễ 1 cặp lệnh: lệnh ghi ngay sau XGKICK vẫn kịp vào gói, như phần cứng thật.
- VU0 macro mode: cập nhật cờ MAC/status; VCLIP so số nguyên như VU1 (giá trị rất lớn vẫn bị cắt); VDIV/VRSQRT chia 0 giữ đúng dấu.
- Sửa nhỏ tốc độ vòng lặp VU1. Thêm `build_pgo.bat` (build tối ưu theo hồ sơ, MSVC).
- Đã chạy unit và jit_diff trên Linux. CHƯA chạy trên Windows, CHƯA kiểm chứng với GTA San Andreas.

## Thay đổi 0.32 (JIT cho EE: nối khối, FPU, MMI)
- Khối JIT nhảy thẳng sang khối kế tiếp (kể cả jr/jalr) khi lát chạy còn chu kỳ. Mỗi khối tự kiểm tra ánh xạ địa chỉ và mã gốc khi vào.
- Lệnh FPU thường dùng, một phần MMI (SSE2), div/divu, mfhi1/mflo1 được dịch thẳng, không còn gọi về C++.
- `ee_bench` đo MIPS của interpreter và JIT. Linux 1 nhân (GCC -O3 -flto), so với bản trước: số nguyên 1,3 lần, rẽ nhánh 1,8 lần,
  gọi hàm 1,9 lần, FPU 2,2-2,4 lần, MMI 2,0 lần, đọc/ghi RAM 1,1 lần.
- BIOS SCPH-70012, 600 khung: 18,7 -> 19,35 FPS (khoảng +3%) vì GS chiếm khoảng 80% thời gian.
- CHƯA chạy trên Windows, chưa build MSVC, chưa thử game.

## Thay đổi 0.26 (JIT cho EE, thử nghiệm)
- `src/jit.cpp`: dịch từng khối lệnh EE trong RAM sang x64. Lệnh khó hoặc truy cập I/O vẫn do interpreter chạy.
- Mỗi khối so lại mã PS2 gốc khi vào, nên code bị DMA hoặc game ghi đè sẽ được dịch lại.
- F8 bật/tắt JIT (mặc định bật). Nếu game lỗi khi bật mà tắt thì hết, đó là lỗi JIT.
- `tests/jit_diff.cpp` so JIT với interpreter trên chương trình ngẫu nhiên.
- Đã kiểm tra trên Linux (cả quy ước gọi hàm Windows x64) và cross-build MinGW. CHƯA chạy trên Windows, chưa build MSVC, chưa thử game.

## Thay đổi 0.25 (tối ưu CPU)
- EE đọc/ghi RAM và scratchpad trực tiếp (lq/sq không còn tách thành 4 lần ghi 32-bit).
- Chỉ kiểm tra vòng lặp rỗng của EE và hook import của IOP khi lệnh hiện tại có thể khớp.
- VIF nhận dữ liệu theo cả qword; timer IOP bỏ phép chia khi bộ chia là 1.
- Tải tổng hợp trên Linux 1 nhân (GCC -O3): EE 140 -> 159 MIPS. Chưa đo với game, chưa build bằng MSVC.

## Thay đổi 0.24 (sửa lỗi 0.23 chậm hơn)
- Lỗi: kiểm tra trang VRAM theo từng pixel làm hàm nạp texture không còn được inline (tải thử chậm khoảng 20%, kể cả khi tắt luồng).
- Luồng GS mặc định TẮT. F6 đổi số luồng (0-4), F7 bật/tắt flag hack của VU1; thanh trạng thái hiện cả hai.
- Luồng vẽ quay chờ ít hơn và ít bị đánh thức hơn.
- Đo FPS bằng Ctrl+F5 (không gắn debugger). Lợi ích đa luồng CHƯA được đo trên máy nhiều nhân.

## Thay đổi 0.23 (tốc độ GS và VU1, học theo PCSX2)
- GS: tam giác và sprite được xếp hàng cho các luồng vẽ riêng (số nhân - 1, tối đa 6), mỗi luồng vẽ các dải 16 dòng của nó.
  Luồng giả lập chỉ chờ khi có việc khác đụng trang VRAM đang dùng. Cột "GS %" nay là thời gian luồng chính dành cho GS.
- GS: texture cache giải mã sang 32-bit cho đường đa luồng, nên nạp đè texture không phải chờ luồng vẽ.
- VU1: "flag hack": bỏ tính cờ MAC/status khi không lệnh nào trong bộ nhớ vi chương trình đọc chúng.
- Có unit test so VRAM đa luồng với đơn luồng. Đã cross-build MinGW; CHƯA chạy trên Windows hay với game thật.

## Thay đổi 0.22 (thử nghiệm: ô gạch 32x16 trong GTA San Andreas)
- FRAME định dạng Z (PSMZ32/Z24/Z16/Z16S) nay dùng thứ tự khối của độ sâu. Trước đây bị ghi theo thứ tự màu,
  lệch đúng 32 px ngang / 16 px dọc khi đọc lại. Có unit test. CHƯA kiểm chứng với game.
- Primitive đọc texture trùng vùng đang ghi (kể cả bắt đầu trước FRAME, hoặc trùng Z) được vẽ một luồng.
- F9: ghi `avops2_gs.txt` (mọi trạng thái vẽ của vài khung) và ảnh chụp cạnh file exe, để chẩn đoán lỗi hình.

## Thay đổi 0.16 (tốc độ VU1 và GS)
- VU: giải mã mỗi cặp lệnh một lần rồi dùng lại; FMAC tính 4 thành phần bằng SSE2; UNPACK thường gặp đi đường tắt.
- GS: kiểm tra đích và Z trước khi đọc texture; lọc bilinear, modulate, gouraud và blend bằng SSE2;
  bảng địa chỉ theo cột; lưu bảng màu CLUT giữa các primitive; bỏ cấp phát heap ở mỗi tam giác.
- Thanh trạng thái hiện tỉ lệ thời gian GS / VU / khác.
- `bench` đo VU1 và GS bằng tải tổng hợp (không cần BIOS), in mã kiểm tra để so đầu ra giữa hai bản.
  Trên Linux 1 nhân (GCC -O3), so với 0.15: VU1 khoảng 2 lần, GS khoảng 1,6 lần, pixel bị Z loại khoảng 10 lần.
  Đây không phải số đo FPS của game.

Luôn chạy bản **Release**. Trong Visual Studio chọn cấu hình `x64-Release`, rồi chạy bằng Ctrl+F5.

## Thay đổi 0.15
Sửa DMA scratchpad: kênh 8 (từ scratchpad) hỗ trợ chế độ destination chain; kênh 9 khi bật TTE chép nguyên tag 16 byte.
Đây là nguyên nhân hệ hoạt ảnh của GTA III không ghi được trạng thái về RAM. Đã bỏ bẫy tạm của 0.14.

## Thay đổi 0.13
Lỗi EE đầu tiên khi đang chạy đĩa còn ghi toàn bộ RAM EE (32 MB) ra `avops2_ram.bin`.

## Thay đổi 0.12
Khi EE gặp ngoại lệ lần đầu, ghi thanh ghi, mã quanh chỗ lỗi, stack và vùng nhớ được trỏ tới vào nhật ký.

## Thay đổi 0.11 (thử nghiệm)
SPU2 chưa phát tiếng (`src/spu2.cpp`): voice chạy theo pitch, có NAX, ENDX, ENVX, ngắt IRQA, RAM SPU2, DMA kênh 4/7
và AutoDMA theo nhịp 48 kHz. Chưa có ADSR thật, trộn tiếng, noise, reverb. Mục đích: thử gỡ kẹt ở màn hình loading
GTA III, CHƯA kiểm chứng với game. Báo cáo treo thêm thống kê lệnh SIF RPC và trạng thái SPU2.

## Thay đổi 0.10
Deci2Call kputs (syscall 0x7C) được in ra nhật ký và trả về ngay. Ghi 3 ngoại lệ EE đầu tiên; báo cáo treo
thêm EPC/Cause/BadVAddr và 8 syscall gần nhất.

## Thay đổi 0.9 (thử nghiệm)
VU1 và chương trình VU0 (VCALLMS/VCALLMSR, CTC2 CMSAR1): trình thông dịch trong `src/vu.cpp`, có trễ cờ MAC/clip,
Q, P và nạp số nguyên. VIF0/VIF1 đầy đủ hơn: MPG, UNPACK (mask, mode, CL/WL), MSCAL/MSCNT, double buffer,
FIFO và thanh ghi. XGKICK gửi gói sang GS qua PATH1.
Giản lược: vi chương trình chạy xong ngay, XGKICK gửi ngay, số thực theo IEEE (không làm tròn về 0 như VU),
bỏ qua bit D/T, MSKPATH3 và ngắt VIF (bit i); lệnh macro VU0 chưa cập nhật cờ MAC/status.
Đã kiểm tra bằng unit test với vi chương trình tự lắp ráp. CHƯA thử với BIOS hay game thật.

## Thay đổi 0.8
Bỏ qua video (thử nghiệm) vì chưa có IPU: hàm sceMpegIsEnd trả về 1 (theo bản vá "Skip MPEG" của PCSX2), và
FDEC/VDEC trả về mã kết thúc luồng MPEG 0x000001B7.

## Thay đổi 0.7
Thêm báo cáo treo: khi nhật ký và đĩa im khoảng 480 khung, giả lập ghi các dòng [EMU] (địa chỉ đang lặp, mã lệnh,
thanh ghi IO đang bị hỏi, DMA đang chờ, hàm IOP đang gọi). Tối đa 3 lần mỗi phiên.

## Thay đổi 0.6
Sửa thanh ghi trạng thái SPU2 (STATX 0x1F900344/744): trước luôn trả 0x80 nên libsd báo "SPU:T/O [wait (reset)]".
Vẫn chưa có âm thanh.

## Thay đổi 0.5
Thêm 41 lệnh MMI (128-bit) và 6 lệnh trap tức thời (TGEI, TGEIU, TLTI, TLTIU, TEQI, TNEI) của EE.
Lệnh MMI được so với trình thông dịch PCSX2 (pcsx2/MMI.cpp) bằng dữ liệu ngẫu nhiên.
Nhật ký có dòng [EMU] khi gặp lệnh EE chưa hỗ trợ, khi game gọi VU1 (MSCAL) hoặc yêu cầu IPU giải mã video.
Còn thiếu lúc đó: VCALLMS/VCALLMSR (VU0 micro), VU1, IPU, SPU2, thẻ nhớ.

## Thay đổi 0.3
VRAM theo bố cục page/block/column (sửa lỗi chữ tối), rasterizer chính xác dưới pixel, ghép field (sửa rung chữ),
lọc bilinear, line khử răng cưa, Z-buffer, CLAMP/TEXA, vẽ đa luồng.


