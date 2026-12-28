# Lịch sử thay đổi

Các mục cũ giữ nguyên như ghi chép lúc làm.

## OSD hiệu năng (2026-12-28)

- Giao diện (menu, các trang, hộp thoại, OSD, lỗi mở đĩa) chuyển sang tiếng Anh. Nhật ký lõi trong Debug Console giữ nguyên.
- Góc trên trái màn hình game: FPS và tốc độ (đổi màu), thời gian mỗi khung, tỉ lệ VU / GS / phần còn lại, Vulkan hay CPU và % chờ GPU, CPU và RAM của chương trình, đồ thị 150 khung gần nhất.
- Bật/tắt bằng F1 hoặc menu Hiển thị; nhớ trong `avops2.ini`. Chữ báo đổi số luồng GS (F6) chuyển xuống góc dưới trái.
- Chưa kiểm tra trên Windows.

## Vulkan GS: bớt chờ GPU, SIMD32 trên Intel (2026-12-28)

- Cuối khung ở chế độ interlace, `render()` chờ GPU cho vùng cao bằng cả màn hình (448 dòng) dù chỉ đọc 224 dòng của buffer. Vùng thừa lấn sang buffer sau và Z buffer đang được vẽ, nên khung nào cũng phải chờ. Nay chỉ chờ đúng số dòng được đọc (cả đường CPU nhiều luồng).
- GPU Intel dùng SIMD32 mặc định (nhanh hơn 24–36% ở tải vẽ nặng theo `do_vulkan.txt` trên i3-N305). `AVOPS2_VK_SIMD=0` để driver tự chọn.
- `do_vulkan.bat` kiểm tra thêm hình vẽ của GPU so với CPU.
- Chưa kiểm tra: game thật, và tính đúng của hình ở SIMD32 trên GPU Intel.

## GT4: tránh giữ dòng field cũ khi fade chậm (2026-12-28)

- Phân tích `Gs::render`: ngưỡng chênh lệch 24 mức màu có thể coi fade chậm là hình đứng yên, dù field hiện tại đã đổi; khi đó dòng của field đối diện bị giữ lại và tạo sọc.
- Sửa thử: phát hiện thay đổi dựa trên so sánh pixel chính xác với dòng đã hiển thị và field thật trước đó. Dòng đứng yên vẫn không bị nhấp nháy vì field thật không đổi.
- Thêm unit test fade chậm luân phiên hai field. Cần build, chạy CTest và kiểm tra GT4 thực tế trước khi xác nhận hết sọc.

## Hình đứng yên vẫn rung (menu BIOS, 2026-12-27)

- Triệu chứng: menu BIOS bị rung.
- Nguyên nhân tái hiện được (`Gs::render`): chuyển động được đo bằng cách so field mới với hình đang hiển thị, gồm cả dòng nội suy. Mép sắc nét bị coi là chuyển động mãi, nên hình đứng yên vẫn đổi ở mỗi khung.
- Sửa: giữ riêng dòng thật của từng field; chỉ coi là chuyển động khi khác cả field đó lần trước lẫn hình đang hiển thị. Dòng ghép lấy từ field thật.
- Chưa kiểm tra: menu BIOS thật trên Windows.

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


