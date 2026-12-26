# AVOPS2 — Báo cáo rà soát giấy phép và nguồn gốc mã

**Ngày rà soát:** 26-12-2026  
**Repository:** https://github.com/khanhthin90-pixel/AVOPS2  
**Nhánh được kiểm tra:** `main`  
**Commit đầu nhánh được kiểm tra:** `a6d10f6d3aad8a628874afcb6c030201ed5751bf`  
**Trạng thái:** Rà soát sơ bộ — CHƯA phải kiểm toán hoàn chỉnh hoặc ý kiến pháp lý.

## 1. Kết luận ngắn

- Repository có tệp `LICENSE` chứa văn bản MIT, nhưng hiện chưa có đủ bằng chứng để xác nhận MIT áp dụng hợp lệ cho mọi tệp và dữ liệu trong dự án.
- Trong mã nguồn có nhiều chú thích nói rõ PCSX2 được dùng để đối chiếu hành vi hoặc tham khảo thiết kế. Tham khảo kiến trúc, hành vi phần cứng hay tài liệu kỹ thuật không tự động đồng nghĩa với sao chép mã nguồn.
- Chưa phát hiện bằng chứng trực tiếp, trong các phần đã kiểm tra, đủ để kết luận có đoạn mã PCSX2 được sao chép vào AVOPS2. Tuy nhiên, chưa thực hiện so sánh từng dòng/toàn bộ lịch sử nên không thể kết luận không có sao chép.
- `src/ipu_vlc.hpp` là mục cần ưu tiên truy nguyên: phần đầu tệp mô tả các bảng mã VLC theo ISO/IEC 13818-2 Annex B; trong tệp có chú thích nhắc đến cách PCSX2 giải mã một trường hợp. Cần xác định chính xác bảng được tự nhập từ tiêu chuẩn, lấy từ nguồn nào, hoặc chuyển đổi từ implementation có sẵn.
- **Khuyến nghị hiện tại: giữ repository Private; chưa quảng bá dự án là MIT-cleared và chưa phát hành binary/source theo tuyên bố MIT cho đến khi xử lý các mục chưa rõ.**

## 2. Những gì đã kiểm tra trực tiếp trên GitHub

Đã xem cây tệp của nhánh `main`, README, LICENSE, BAO_CAO.md, CMakeLists.txt và các tệp mã nguồn trọng điểm. Cây repository được GitHub trả về không bị đánh dấu truncated.

### 2.1. Tệp và chú thích đã kiểm tra

| Tệp | Quan sát được | Đánh giá sơ bộ |
|---|---|---|
| `LICENSE` | Chứa văn bản MIT, copyright “AVOPS2 contributors” | Có MIT text; không chứng minh mọi thành phần đều thuộc MIT |
| `src/ps2.hpp` | Ghi tham khảo ps2tek | Tài liệu tham khảo phần cứng; cần lưu nguồn tài liệu |
| `src/ee.cpp` | Có chú thích đối chiếu MMI với `PCSX2/MMI.cpp` và một hành vi R5900 | Cần xác nhận chỉ đối chiếu hành vi hay có chuyển mã |
| `src/vu.cpp` | Ghi rõ corner cases được kiểm tra với các tệp PCSX2 như `VUops.cpp`, `Vif_Unpack.cpp`, `Vif_Codes.cpp`, `microVU_Lower.inl`; đồng thời tự mô tả mã AVOPS2 được viết cho dự án | Rủi ro cần review sâu; chú thích tự khai báo không thay thế so sánh mã |
| `src/vu_jit.inl` | Ghi “follows PCSX2's microVU (design only, no code taken)” | Có tuyên bố chỉ tham khảo thiết kế; cần xác minh độc lập bằng đối chiếu |
| `src/gs.cpp` | Nhắc tên cấu trúc/ý tưởng PCSX2 như `GSTextureCacheSW`, `GSRendererSW`, `GSRasterizerList` | Cần xem code thực tế có chỉ mô phỏng kiến trúc hay có đoạn chuyển thể |
| `src/spu2.cpp` | Ghi hành vi tham khảo PCSX2 SPU2 | Cần xác nhận nguồn gốc implementation |
| `src/bus.cpp` | Một chú thích về bit SPU2 STATX theo PCSX2 | Cần xác nhận đây là thông số/hành vi hay mã được chuyển |
| `src/ipu_vlc.hpp` | Ghi bảng VLC theo ISO/IEC 13818-2 Annex B, có nhắc PCSX2 trong chú thích một trường hợp | **Ưu tiên cao:** truy nguyên nguồn từng bảng, cách nhập/chuyển đổi và điều kiện sử dụng |
| `src/ipu.cpp` | Triển khai IPU, dùng bảng từ `ipu_vlc.hpp`; không thấy ghi chú giấy phép ở phần đã rà | Cần xác minh nguồn bảng dữ liệu đi kèm |
| `src/jit.cpp`, `src/gs_jit.cpp` | Mã JIT riêng theo mô tả tệp; chưa thấy ghi chú giấy phép trong phần đầu/chuỗi tìm kiếm đã rà | Chưa đủ để kết luận độc lập; cần so sánh sâu |
| `src/vk/gs_raster.comp`, `src/vk/gs_vulkan.cpp` | Shader và backend Vulkan; chú thích mô tả thuật toán của dự án | Chưa thấy attribution/license notice ở phần đã rà; cần rà tiếp |
| `src/bus.cpp`, `src/cdvd.cpp`, `src/iop.cpp`, `src/spu2.cpp` | Có chú thích phần cứng hoặc mô tả hành vi; một số chỗ nhắc PCSX2 | Chưa đủ bằng chứng để xác nhận nguồn gốc từng đoạn |

Báo cáo này không khẳng định đã đọc và đối chiếu từng dòng của mọi tệp. Các tệp UI, test, tool và những phần còn lại vẫn cần kiểm tra đầy đủ.

### 2.2. Dependency và tệp bên thứ ba

- `CMakeLists.txt` tìm Qt 6 (Widgets, Multimedia), Vulkan (tùy chọn), Threads và XInput trên Windows.
- Cây repository được kiểm tra không cho thấy thư mục `third_party/` hoặc `vendor/`; yêu cầu đọc `.gitmodules` trả về 404, tức hiện không thấy tệp submodule ở đường dẫn đó.
- Đây chỉ là quan sát về cây tệp và cấu hình build. Không chứng minh rằng mọi dependency ở môi trường build đều đã được cấp phép hoặc mọi mã nhúng đều không tồn tại.
- Cần lập danh sách dependency theo từng cấu hình build, phiên bản và giấy phép; đặc biệt kiểm tra các thư viện được Qt/Vulkan SDK hoặc toolchain kéo vào khi đóng gói.

### 2.3. Git history

Lịch sử hiện thấy một commit khởi tạo đưa source lên repository, sau đó là các commit tài liệu. Vì source đã được đưa lên trong commit khởi tạo, lịch sử hiện có không cung cấp quá trình phát triển từng tệp trước đó. Điều này làm giảm khả năng truy nguyên nguồn gốc bằng Git blame/diff.

## 3. Phân biệt tham khảo kỹ thuật và sao chép mã

PCSX2 công bố dự án theo GPL-3.0 (trang repository chính thức hiển thị GPL-3.0; FAQ của dự án mô tả GPL v3.0+). Vì vậy, nếu mã GPL được sao chép hoặc tạo thành tác phẩm phái sinh thuộc phạm vi GPL, việc chỉ đặt một tệp MIT ở root không thể tự động chuyển phần đó sang MIT.

Ngược lại, việc đọc tài liệu, nghiên cứu hành vi phần cứng, tham khảo thuật toán ở mức khái niệm hoặc viết implementation độc lập không tự nó chứng minh đã sao chép biểu đạt được bảo hộ. Cần xem xét từng đoạn cụ thể, nguồn, lịch sử, mức độ tương đồng và điều khoản áp dụng.

Tài liệu tham khảo:
- PCSX2: https://github.com/PCSX2/pcsx2
- PCSX2 FAQ: https://github.com/PCSX2/pcsx2/blob/master/pcsx2/Docs/PCSX2_FAQ.md
- GitHub — Licensing a repository: https://docs.github.com/en/repositories/managing-your-repositorys-settings-and-features/customizing-your-repository/licensing-a-repository
- GNU — Copying from Other Packages: https://www.gnu.org/prep/maintain/maintain.html

## 4. Việc cần làm trước khi tuyên bố MIT

1. **IPU VLC:** truy nguyên nguồn bảng MPEG-2; ghi nguồn chính xác, điều khoản sử dụng và cách tạo bảng. Nếu không chứng minh được quyền sử dụng, thay bằng bảng được tạo từ nguồn được phép hoặc implementation tự viết dựa trên đặc tả mà không sao chép bảng/mã từ implementation khác.
2. **VU/VIF:** đối chiếu `src/vu.cpp` và `src/vu_jit.inl` với các tệp PCSX2 được nêu trong comment. Kiểm tra cấu trúc, biểu thức, thứ tự xử lý, tên biến đặc thù và các đoạn có mức tương đồng đáng kể; lưu lại kết quả review.
3. **GS:** đối chiếu `src/gs.cpp` và `src/gs_jit.cpp` với các phần renderer/rasterizer/cache tương ứng của PCSX2. Không chỉ dựa vào việc tên lớp trong comment đã được đổi.
4. **EE/MMI/SPU2/Bus:** kiểm tra các phần được chú thích là cross-check với PCSX2; phân biệt thông số/hành vi phần cứng với đoạn code chuyển thể.
5. **IPU/MPEG:** xác định trạng thái bản quyền và điều khoản của dữ liệu/bảng được trích từ tài liệu tiêu chuẩn; ghi rõ nguồn và cách tạo.
6. **Dependencies:** tạo `THIRD_PARTY_NOTICES.md` với tên, phiên bản, nguồn, license, cách liên kết/đóng gói và notice cần giữ cho từng dependency thực sự phân phối.
7. **Attribution:** thêm copyright/SPDX/license header cho các tệp do dự án sở hữu khi đã xác định đúng tác giả và quyền cấp phép; không tự gán quyền cho mã chưa xác minh.
8. **History:** nếu có source trước commit khởi tạo, lưu lại lịch sử gốc hoặc hồ sơ nguồn gốc bên ngoài repository; không viết lại lịch sử để tạo ấn tượng sai.
9. **Independent review:** nhờ người có kinh nghiệm về compliance phần mềm hoặc chuyên gia pháp lý xem các phần có nguy cơ trước khi phát hành.

## 5. Quyết định phát hành ở thời điểm này

- Repository: giữ **Private**.
- File `LICENSE`: chưa tự ý thay đổi; văn bản MIT hiện tại được giữ nguyên nhưng chưa được xác nhận bao phủ toàn bộ repository.
- Không thêm tuyên bố “đã kiểm toán sạch”, “không chứa mã GPL” hoặc “toàn bộ source MIT” vào README.
- Chỉ sau khi hoàn tất truy nguyên và xử lý các mục chưa rõ mới quyết định giữ MIT, dùng nhiều giấy phép, hoặc thay thế phần có vấn đề.

## 6. Giới hạn

Đây là rà soát kỹ thuật sơ bộ trên nội dung GitHub tại một thời điểm. Không phải kiểm toán pháp lý, không có công cụ so sánh mã toàn diện, không kiểm tra mọi phiên bản upstream, không có đầy đủ lịch sử phát triển trước commit đầu tiên và không xác minh hồ sơ quyền của từng tác giả. Không thể dùng báo cáo này làm bảo đảm pháp lý rằng repository được phép phát hành theo MIT.
