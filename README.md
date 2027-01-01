# AVOPS2

**AVOPS2** là trình giả lập PlayStation 2 thử nghiệm, viết bằng **C++17**, có giao diện desktop **Qt 6**. Dự án đang được phát triển; khả năng tương thích, hiệu năng và độ chính xác vẫn thay đổi theo từng commit.

<p align="center">
  <a href="https://khanhthin90-pixel.github.io/AVOPS2/"><strong>🌐 Website AVOPS2</strong></a>
  ·
  <a href="https://khanhthin90-pixel.github.io/AVOPS2/downloads.html"><strong>Downloads</strong></a>
  ·
  <a href="https://github.com/khanhthin90-pixel/AVOPS2/releases"><strong>GitHub Releases</strong></a>
  ·
  <a href="https://github.com/khanhthin90-pixel/AVOPS2/issues"><strong>Issues</strong></a>
</p>

> [!WARNING]
> **Đây là phần mềm thử nghiệm, không phải bản giả lập ổn định.** Một game vào được gameplay không có nghĩa là game đã chơi hoàn chỉnh. FPS, hình ảnh, âm thanh và độ ổn định phụ thuộc vào phiên bản AVOPS2, BIOS, ảnh đĩa, thiết lập và cấu hình máy. Các kết quả trong README là ghi nhận kiểm thử, không phải cam kết hiệu năng.

## Liên kết nhanh

| Nội dung | Liên kết |
|---|---|
| Website chính thức | [khanhthin90-pixel.github.io/AVOPS2](https://khanhthin90-pixel.github.io/AVOPS2/) |
| Danh sách tương thích game | [Compatibility](https://khanhthin90-pixel.github.io/AVOPS2/#compatibility) |
| Báo cáo kiểm thử từng game | [Game Reports](https://khanhthin90-pixel.github.io/AVOPS2/#reports) |
| Tải các bản Nightly | [Downloads trên website](https://khanhthin90-pixel.github.io/AVOPS2/downloads.html) |
| Tất cả bản phát hành và mã SHA-256 | [GitHub Releases](https://github.com/khanhthin90-pixel/AVOPS2/releases) |
| Lịch sử thay đổi | [CHANGELOG.md](CHANGELOG.md) |
| Báo lỗi / gửi kết quả kiểm thử | [GitHub Issues](https://github.com/khanhthin90-pixel/AVOPS2/issues) |
| Kiểm tra tự động | [GitHub Actions](https://github.com/khanhthin90-pixel/AVOPS2/actions) |
| Rà soát giấy phép | [LICENSE_AUDIT.md](LICENSE_AUDIT.md) |

## Tình trạng tương thích

Website tương thích hiện có **9 báo cáo**: **8 game đạt trạng thái In-game** và **1 game đạt trạng thái Menu** (ảnh chụp tình trạng ngày **01-01-2027**). Không có game nào được xác nhận là đã chơi hoàn chỉnh từ đầu đến cuối.

| Game | Trạng thái | Kết quả đã ghi nhận |
|---|---|---|
| [FIFA 13](https://khanhthin90-pixel.github.io/AVOPS2/games/fifa-13.html) | **In-game** | Đã vào gameplay; lần đo chi tiết gần nhất ghi khoảng 7–8 FPS và có nhiễu/lỗi hình đáng kể ở cutscene. |
| [God of War II](https://khanhthin90-pixel.github.io/AVOPS2/games/god-of-war-ii.html) | **In-game** | Đã vào gameplay; báo cáo ghi khoảng 6–10 FPS và âm thanh không ổn định. |
| [Gran Turismo 4](https://khanhthin90-pixel.github.io/AVOPS2/games/gran-turismo-4.html) | **Menu** | Đến màn hình chọn xe; xuất hiện sọc ngang và răng cưa. Chuyển vào cuộc đua sau khi nhấn START bị treo. |
| [Grand Theft Auto III](https://khanhthin90-pixel.github.io/AVOPS2/games/gta-iii.html) | **In-game** | Đã vào Liberty City; hiệu năng và tương thích vẫn còn hạn chế, chưa xác nhận hoàn thành game. |
| [GTA: Liberty City Stories](https://khanhthin90-pixel.github.io/AVOPS2/games/gta-liberty-city-stories.html) | **In-game** | Đã vào gameplay; lần ghi nhận hiện có khoảng 1–2 FPS, điều khiển rất chậm. |
| [Grand Theft Auto: San Andreas](https://khanhthin90-pixel.github.io/AVOPS2/games/gta-san-andreas.html) | **In-game** | Báo cáo ngày 01-01-2027 ghi khoảng 34–35 FPS tại Las Venturas. Đây là kết quả của một khu vực, không đại diện toàn bộ bản đồ hoặc toàn game. |
| [Grand Theft Auto: Vice City](https://khanhthin90-pixel.github.io/AVOPS2/games/gta-vice-city.html) | **In-game** | Đã vào gameplay; đường khởi động và nạp đĩa vẫn cần kiểm tra thêm. |
| [Grand Theft Auto: Vice City Stories](https://khanhthin90-pixel.github.io/AVOPS2/games/gta-vice-city-stories.html) | **In-game** | Đã vào gameplay; khoảng 10–12 FPS trong lần thử được ghi nhận, âm thanh bị méo nghiêm trọng. |
| [Shadow of the Colossus](https://khanhthin90-pixel.github.io/AVOPS2/games/shadow-of-the-colossus.html) | **In-game** | Đã vào gameplay; khoảng 6–7 FPS và âm thanh méo nghiêm trọng. Hình ảnh được nhận xét khá tốt trong phần đã thử. |

Các mức trạng thái được dùng trên website:

- **Playable** — đã có bằng chứng kiểm thử đủ mạnh cho khả năng chơi; không tự động đồng nghĩa hoàn hảo.
- **In-game** — đã vào gameplay nhưng vẫn còn lỗi hoặc chưa xác nhận hoàn thành.
- **Menu** — mới đến menu, chưa xác nhận gameplay.
- **Boot** — khởi động được nhưng chưa đến menu/gameplay.
- **Nothing** — chưa xác nhận khởi động thành công.

Luôn mở trang báo cáo riêng để xem build, cấu hình, bằng chứng, lỗi đã biết và ngày kiểm thử. Không dùng một số FPS đơn lẻ để suy ra hiệu năng của game khác hoặc toàn bộ game.

## Các thành phần chính

| Thành phần | Hiện trạng |
|---|---|
| Emotion Engine (EE) | Interpreter và JIT x64. |
| I/O Processor (IOP) | Interpreter R3000A. |
| Vector Units | VU0 interpreter; VU1 có JIT. |
| Graphics Synthesizer (GS) | Bộ vẽ Software GS chạy trên CPU, có đường tối ưu AVX2; thêm backend Vulkan compute đang thử nghiệm. |
| IPU | Giải mã video MPEG-1/2. |
| SPU2 | Đường giả lập âm thanh PlayStation 2; chất lượng và đồng bộ âm thanh vẫn đang phát triển. |
| CDVD / Disc | Đọc ảnh đĩa và nhận diện đĩa PS1/PS2; định dạng hỗ trợ còn giới hạn. |
| Frontend | Ứng dụng desktop Qt 6 Widgets và Qt Multimedia. |

Các kết quả benchmark của một subsystem (EE, VU hoặc GS) không tương đương với FPS trong game. Hiệu năng thực tế còn phụ thuộc vào phần CPU/GPU đang là nút thắt, độ phức tạp cảnh, đồng bộ và trạng thái tương thích của game.

## Những phần đã triển khai gần đây

### Khởi động PS2 theo luồng BIOS đầy đủ

- Fast Boot mặc định **tắt**. BIOS PS2 được chạy theo luồng khởi động đầy đủ và tự nhận diện đĩa.
- Đĩa PS2 được đưa qua đường khởi động BIOS, bao gồm PS2LOGO.
- Khi nhận diện đĩa PS1, BIOS có thể gọi PS1DRV; điều đó **chưa có nghĩa game PS1 đã chạy được**.
- Dữ liệu cài đặt hệ thống được khởi tạo để BIOS không dừng ở màn hình chọn ngôn ngữ trong luồng kiểm thử hiện tại.
- Thay đổi trong System Configuration có thể giữ qua reset và đổi đĩa trong phiên chạy, nhưng hiện **chưa được lưu bền vững ra file** khi thoát AVOPS2.

### Tùy chọn dựng đủ tháp trong BIOS

Menu **Giả lập → Đủ tháp khi khởi động** cho phép thử nghiệm việc BIOS dựng đủ trường tháp trên màn hình khởi động. Tùy chọn được lưu trong **avops2.ini** và áp dụng sau khi reset bằng **F5**. Phần kiểm thử hiện chỉ xác nhận với BIOS v2.30; không nên suy rộng kết quả sang BIOS khác.

### Nhánh tương thích PS1 trên máy SCPH-75000 trở lên

Một số máy PS2 đời SCPH-75000 trở lên xử lý PS1 thông qua PS1DRV và GS thay vì một GPU PS1 riêng. AVOPS2 đã có các phần thử nghiệm sau:

- Nhận diện ảnh đĩa PS1 và đọc sector thô từ ảnh đĩa.
- Chuyển IOP sang chế độ PS1 khi BIOS kích hoạt PS1DRV.
- Xử lý sớm hàng đợi GP0/GP1, DMA và đường chuyển dữ liệu tới GS.
- Có chương trình kiểm thử GPU tự tạo để kiểm tra lệnh vẽ và đọc ngược VRAM.

**Giới hạn quan trọng:** AVOPS2 hiện chưa có ổ đĩa CD kiểu PS1 hoàn chỉnh, GTE, tay cầm PS1, thẻ nhớ PS1 và âm thanh PS1. Vì vậy, các game PS1 thương mại **chưa được xác nhận chạy**. Đây là nhánh nghiên cứu tương thích, không phải tính năng chơi PS1 hoàn chỉnh.

## Định dạng đĩa và giới hạn hiện tại

Đường đọc ảnh đĩa hiện hỗ trợ:

- **.iso**
- Ảnh đĩa thô **.bin**
- **.cue** trỏ tới một hoặc nhiều file dữ liệu/track dạng BINARY

Một file CUE phải tham chiếu đầy đủ các file cần thiết và đúng đường dẫn. Một số kiểu track hoặc định dạng khác chưa được hỗ trợ.

**Chưa hỗ trợ CHD và CSO.** Không đổi đuôi file để giả lập định dạng được hỗ trợ.

Các giới hạn đáng chú ý khác:

- Chưa có thẻ nhớ PS2 để lưu dữ liệu game.
- Âm thanh có thể giật, méo hoặc chạy chậm khi giả lập không theo kịp thời gian thực.
- Một số game có lỗi hình, treo khi chuyển cảnh hoặc chưa vượt qua menu.
- Hệ thống timing, DMA, CDVD và các ngoại vi vẫn cần tiếp tục hoàn thiện.

## Tải AVOPS2

Các bản build thử nghiệm được đăng tại:

- **[GitHub Releases](https://github.com/khanhthin90-pixel/AVOPS2/releases)**
- **[Downloads trên website AVOPS2](https://khanhthin90-pixel.github.io/AVOPS2/downloads.html)**

Nightly được tách thành hai gói Windows x64:

| Gói | Backend đồ họa | Yêu cầu |
|---|---|---|
| **Software GS Nightly** | Software GS chạy trên CPU | Không cần Vulkan. |
| **Vulkan GS Nightly** | Backend Vulkan GS thử nghiệm | GPU hỗ trợ Vulkan và driver/runtime Vulkan hoạt động. |

Hai gói được build riêng từ cùng commit nguồn khi workflow Nightly tương ứng chạy. Mỗi gói có file **.sha256** để kiểm tra tính toàn vẹn. Các bản Nightly là **pre-release phục vụ phát triển**, không phải bản ổn định.

**Không gói phát hành nào kèm BIOS PlayStation 2 hoặc ảnh đĩa game.** Người dùng phải tự cung cấp BIOS và ảnh đĩa mà mình có quyền sử dụng. Không tải BIOS, ISO hoặc file game lên Issues, Pull Requests hay repository công khai.

## Yêu cầu hệ thống

### Để chạy bản Windows

- Windows x64 là nền tảng của các gói Nightly hiện tại.
- CPU x86-64.
- Bộ BIOS PS2 phù hợp; AVOPS2 không phân phối BIOS.
- Với gói Vulkan: GPU, driver và runtime hỗ trợ Vulkan.

Chưa có cấu hình CPU/GPU/RAM tối thiểu được xác nhận cho mọi game. Tốc độ thực tế thay đổi đáng kể theo game và cảnh.

### Để build từ mã nguồn

- C++17.
- CMake 3.16 trở lên.
- Visual Studio **2026 (Visual Studio 18)** với workload **Desktop development with C++**, MSVC x64 và Windows SDK.
- Qt **6.8.3** x64, gồm Qt Widgets và Qt Multimedia.
- Vulkan SDK **1.4.309.0** và **glslangValidator** nếu build backend Vulkan.

Workflow Windows chính thức hiện cấu hình bằng generator **Visual Studio 18 2026**. Không đổi generator của dự án xuống Visual Studio 2022.

## Build trên Windows

### Cách nhanh: dùng chay.bat

Script sẽ tìm các công cụ đã cài trên máy (Qt 6, MSVC hoặc MinGW phù hợp, CMake và Ninja), cấu hình, build, deploy Qt runtime rồi mở AVOPS2. Script **không tự tải hoặc cài đặt** các công cụ còn thiếu.

Mở Command Prompt tại thư mục repository:

    git clone https://github.com/khanhthin90-pixel/AVOPS2.git
    cd AVOPS2
    chay.bat

Nếu thất bại, xem **chay_log.txt** trong thư mục repository và kiểm tra các đường dẫn Qt/compiler mà script tìm được.

Để khởi chạy với Vulkan GS, dùng **chay_vulkan.bat** sau khi đã có Vulkan SDK và backend Vulkan được build thành công:

    chay_vulkan.bat

### Build thủ công bằng Visual Studio 2026

Đặt **QTDIR** thành thư mục cài Qt 6.8.3 x64 có **lib\cmake\Qt6** và **bin\windeployqt.exe**. Sau đó chạy trong **Developer Command Prompt for VS 2026**:

    set "QTDIR=C:\Qt\6.8.3\<your-msvc-x64-kit>"

    cmake -S . -B build -G "Visual Studio 18 2026" -A x64 -DCMAKE_PREFIX_PATH="%QTDIR%" -DAVOPS2_QT=ON -DAVOPS2_VULKAN=OFF
    cmake --build build --config Release --parallel
    ctest --test-dir build -C Release --output-on-failure

    set "PATH=%QTDIR%\bin;%PATH%"
    build\Release\AVOPS2.exe

Nếu muốn build Vulkan, cài Vulkan SDK, bảo đảm biến môi trường **VULKAN_SDK** được thiết lập và **glslangValidator** chạy được, rồi cấu hình với:

    cmake -S . -B build-vulkan -G "Visual Studio 18 2026" -A x64 -DCMAKE_PREFIX_PATH="%QTDIR%" -DAVOPS2_QT=ON -DAVOPS2_VULKAN=ON
    cmake --build build-vulkan --config Release --parallel
    ctest --test-dir build-vulkan -C Release --output-on-failure

Các bài test Vulkan cần thiết bị/driver Vulkan khả dụng; trên runner không có GPU hoặc driver phù hợp, một số bài kiểm thử đồ họa có thể được đánh dấu **Skipped**. Điều đó không thay thế việc kiểm tra Vulkan trên GPU thật.

## Chạy game

1. Khởi động **AVOPS2.exe**.
2. Đặt file BIOS PS2 cạnh **AVOPS2.exe** hoặc chọn BIOS trong giao diện.
3. Nhấn **Ctrl+O** để mở **.iso**, **.bin** hoặc **.cue**; cũng có thể kéo ảnh đĩa vào cửa sổ.
4. Fast Boot mặc định tắt, vì vậy BIOS sẽ chạy luồng khởi động đầy đủ. Tùy chọn **Khởi động nhanh đĩa** vẫn có trong menu Giả lập để phục vụ kiểm thử.

Nếu game dừng ở cutscene, có thể thử tùy chọn **Bỏ qua video**. Đây là cách kiểm thử tạm thời, không phải cách sửa lỗi tương thích.

## Phím điều khiển

| Tay cầm PS2 | Bàn phím |
|---|---|
| D-pad | Phím mũi tên |
| X, O, Vuông, Tam giác | Z, X, A, S |
| L1, R1, L2, R2 | Q, W, E, R |
| L3, R3 | C, V |
| Start, Select | Enter, Backspace |
| Cần trái | I, J, K, L |
| Cần phải | Numpad 8, 4, 5, 6 |

Tay cầm XInput được hỗ trợ.

| Phím | Chức năng |
|---|---|
| F2 | Tạm dừng / tiếp tục |
| F3 | Bật/tắt Debug Console |
| F4 | Bật/tắt giới hạn tốc độ |
| F5 | Khởi động lại máy |
| F6 | Đổi số luồng GS |
| F7 | Bật/tắt VU1 flag hack |
| F8 | Bật/tắt JIT EE |
| Shift+F8 | Bật/tắt JIT VU1 |
| F9 | Ghi trạng thái GS của khung hiện tại để chẩn đoán |
| F11 | Toàn màn hình |
| F12 | Chụp màn hình |
| Ctrl+M | Bật/tắt âm thanh |
| Ctrl+O | Mở ảnh đĩa game |

## Kiểm thử và GitHub Actions

Repository có các workflow tự động phục vụ build, kiểm tra và website:

- **Software GS Nightly** — build Windows x64 không bật Vulkan, chạy CTest và tạo gói Nightly.
- **Vulkan GS Nightly** — build riêng backend Vulkan, chạy CTest và tạo gói Vulkan Nightly.
- **Vulkan Regression Test** — so sánh kết quả đường vẽ Vulkan với kiểm thử tương ứng.
- **BIOS Visual Regression** — kiểm tra khung hình BIOS với BIOS được cấp từ kho riêng; BIOS không được đưa vào repository công khai.
- **Compatibility Website** — tạo bảng tương thích và các trang Downloads/History từ dữ liệu trong repository.
- **Website Quality Guard** — kiểm tra HTML, liên kết nội bộ, anchors, assets và metadata.
- **Pages Live Verification** — xác minh website công khai khớp với manifest của build được triển khai.
- **Game Report Intake** — kiểm tra Issue gửi báo cáo game và tạo Pull Request nháp khi dữ liệu hợp lệ.
- **Release Automation** — kiểm tra gói phát hành, checksum và cập nhật dữ liệu hiển thị trên website.

Xem trạng thái thực tế tại [GitHub Actions](https://github.com/khanhthin90-pixel/AVOPS2/actions). Một workflow thành công chỉ xác nhận các bước kiểm tra được định nghĩa trong workflow đó; nó không chứng minh mọi game chạy hoàn hảo.

## Gửi báo cáo tương thích game

Dùng mẫu **AVOPS2 Game Compatibility Report** trong [GitHub Issues](https://github.com/khanhthin90-pixel/AVOPS2/issues). Để báo cáo có thể tái kiểm tra, hãy ghi:

- Tên game và serial/product code nếu biết.
- Commit hoặc phiên bản AVOPS2 đang thử.
- BIOS model/version (chỉ ghi thông tin, **không đính kèm file BIOS**).
- CPU, GPU, phiên bản Windows và backend Software GS/Vulkan.
- Các bước tái hiện, cảnh thử, FPS nếu có đo, vấn đề hình ảnh/âm thanh và log/ảnh chụp phù hợp.

Workflow chỉ xử lý Issue có đúng mẫu và dữ liệu vượt qua kiểm tra. Nó sẽ tạo Pull Request nháp để maintainer xem xét. Báo cáo chỉ xuất hiện trên website sau khi Pull Request được rà soát và merge; Issue không tự động được công bố thành báo cáo.

**Không gửi** BIOS, ISO, BIN/CUE chứa nội dung game, ROM hoặc dữ liệu có bản quyền mà bạn không có quyền phân phối.

## Cấu trúc mã nguồn

| Đường dẫn | Nội dung |
|---|---|
| src/ee.cpp, src/jit.cpp | EE và JIT x64 |
| src/iop.cpp, src/bus.cpp | IOP, bus, DMA, SIF và timer |
| src/vu.cpp, src/vu_jit.inl | VU0/VU1 |
| src/gs.cpp, src/gs_jit.cpp | Software GS và JIT GS |
| src/vk/ | Backend Vulkan GS và compute shader |
| src/ipu.cpp, src/ipu_vlc.hpp | IPU và giải mã MPEG |
| src/spu2.cpp, src/cdvd.cpp, src/disc.cpp | Âm thanh và đường đĩa |
| src/pgpu.cpp | Nhánh giao tiếp đồ họa PS1DRV trên PS2 đời SCPH-75000+ |
| src/app/ | Phiên giả lập dùng chung |
| src/qt/ | Giao diện Qt 6 |
| tests/ | Unit test, kiểm thử JIT, GS, đĩa và các thành phần khác |
| .github/workflows/ | Tự động hóa build, kiểm thử, phát hành và website |
| games/ | Dữ liệu trang báo cáo tương thích từng game |

## Giấy phép và nguồn gốc mã

Repository có file [LICENSE](LICENSE) chứa văn bản MIT. Tuy nhiên, **chưa xác nhận rằng MIT đã phù hợp cho toàn bộ nội dung trong repository**. Việc rà soát nguồn gốc mã, bảng dữ liệu, hằng số và thành phần tham khảo vẫn đang được tiếp tục.

Xem [LICENSE_AUDIT.md](LICENSE_AUDIT.md) để biết phạm vi rà soát, các điểm cần truy nguyên và những việc còn lại. Việc một repository được công khai không tự động chứng minh mọi nội dung trong đó có thể được phát hành lại theo MIT.

## Tài liệu tham khảo

- [CHANGELOG.md](CHANGELOG.md) — ghi chép thay đổi theo từng giai đoạn.
- [BIOS Visual Regression](docs/BIOS_VISUAL_REGRESSION.md) — cấu hình và nguyên tắc kiểm thử hình ảnh BIOS.
- [ps2tek](https://israpps.github.io/ps2tek/) — tài liệu kỹ thuật PlayStation 2.
- [PCSX2](https://github.com/PCSX2/pcsx2) — tài liệu và mã nguồn tham khảo để nghiên cứu phần cứng; AVOPS2 không tuyên bố tương thích mã nguồn với PCSX2.
- ISO/IEC 13818-2 — tiêu chuẩn video MPEG-2.

---

**AVOPS2 vẫn đang được phát triển.** Hãy theo dõi [website](https://khanhthin90-pixel.github.io/AVOPS2/), [CHANGELOG](CHANGELOG.md), [Compatibility Reports](https://khanhthin90-pixel.github.io/AVOPS2/#compatibility) và [GitHub Releases](https://github.com/khanhthin90-pixel/AVOPS2/releases) để xem thông tin mới nhất.
