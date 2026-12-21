# ZVE10-Plugin cho Sony ZV-E10 đời đầu

[English](README.en.md) · [简体中文](README.md) · **Tiếng Việt** · [日本語](README.ja.md) · [ภาษาไทย](README.th.md) · [Bahasa Indonesia](README.id.md)

Plugin bổ sung bảng chỉnh màu, điều khiển cảm ứng, khung bố cục và âm màn trập cho Sony ZV-E10 đời đầu (`ILCE-ZV-E10`). Bản Việt hóa dịch các menu và thông báo của plugin. Menu gốc của Sony dùng ngôn ngữ đã chọn trên máy.

## Dùng giao diện

- Nhấn **C1** để mở hoặc đóng menu chính Bento gồm **5 thẻ trên cùng (`Màn / Ảnh / Công / Phím / Hệ`)**. Ở màn hình ngắm chụp, **vuốt từ cạnh trái sang phải** để mở nhanh **ngăn kéo Bộ lọc**, và **vuốt từ cạnh phải sang trái** để bật/tắt **Dáng mẫu (Pose Guide)** (cả hai không làm gián đoạn nút chụp S1/S2). Trong thẻ **Phím**, có thể đổi C1 sang chế độ nhấn giữ, bật/tắt **Vuốt trái LUT**, **Vuốt phải Dáng**, cảm ứng Menu/Fn gốc, **Vòng chế độ ảo** (cần zoom / giữ nút giữa) và gán 25 chức năng cho **Cần zoom** W/T (gồm **Khóa AWB** thủ công).
- Trong **ngăn kéo Bộ lọc**, tích hợp sẵn cả **Gói V2 (mặc định, 56 mẫu hiệu chuẩn mới)** lẫn **Gói V1 (cổ điển 56 mẫu)** ngay trong plugin (chuyển đổi không cần thẻ nhớ trong mục **SD** và tự lưu qua lần khởi động lại), hỗ trợ 9 thanh tinh chỉnh (`Drag-to-Peek`, chạm giữ/đặt lại) hoặc mở thẻ **SD** để nhập tệp `.zplook` từ `/ZVP/` trên thẻ SD hay `/setting/zvp/bundles/` trên máy (tải thêm bộ lọc & gói dáng tại [ZVP-Share](https://nolan2628.github.io/ZVP-Share/)).
- Trong thẻ **Màn** (`Hiển thị`): cân chỉnh màn hình LCD qua **bàn chỉnh màu trong suốt** (**BH** và **TP** là bão hòa và tương phản, chỉ tác động màn hình), mở **bàn chọn Khung tỷ lệ** (12 khung & lưới 1/3), cấu hình **Dáng mẫu** (lớp phủ nét vẽ không thanh nổi trên màn hình ngắm, căn giữa khung 16:9, xuyên suốt nút chụp S1/S2 và chạm lấy nét; vào trang con C1 chọn gói `.zppose` trong `/ZVP/POSES/`, lưới `2×3`, 5 góc chụp, lật gương và bấm `Chụp ngay`; hỗ trợ tự xoay theo trọng lực, đổi dáng tạm bằng cần W/T kèm thông báo 1.2s trên đỉnh, tự mờ còn 15% khi chỉnh thông số và rõ lại ngay khi nhấn nửa nút S1; đóng gói bằng `tools/pack_pose_bundle.py`), chuyển **LUT Xem** (Log/HLG), mở **Bảng màu** (giữ **Fn** ngoài màn hình chụp) và bật/tắt **Khung AF** khi xem lại ảnh đơn (`0x2027`/`0x2037`, bảo vệ xóa ảnh và RAW+JPEG).
- Trong thẻ **Ảnh**: chỉnh **Lấy mẫu video** (**4.9K -> HD/4K** hoặc **Gộp HD 3×3** giữ góc nhìn 1.00× giảm méo rolling shutter; phát lại trên máy hỗ trợ `8bit 420`, `422` xem trên PC), **Tốc độ an toàn**, và **Khóa quay (Rec Lock)** 4 chế độ (`Tắt / AWB / AE / AWB+AE`, tự động khóa AWB/AE khi quay và tự nhả khi dừng, hiển thị nhãn `AWB-L` ở góc trên phải; không ghi NVRAM).
- Trong thẻ **Công**: hàng trên gồm **Chụp chồng nét** (Focus Bracket), **Chụp dải màu** (Film Bracket), **Phơi sáng kép** (Double Exposure); hàng dưới xếp ngang **Âm thanh màn trập** (bên trái) và **Chia sẻ tệp không dây** (bên phải: album HTTP `Tất cả/JPG/ARW/MP4`, ảnh bìa MP4 từ `THMBNL` gốc, **duyệt thư mục gốc thẻ SD**, tách riêng lựa chọn, kèm LocalSend / FTP và 5GHz AP/STA).
- Trong thẻ **Hệ**: bật/tắt tự xoay 180°, **Wi-Fi 5GHz (CN)** (chế độ chờ theo nhu cầu: chỉ kích hoạt khi bật/dùng Wi-Fi, không ghi NVRAM khi rảnh), hiển thị nhiệt độ toàn chiều rộng và **Khôi phục gốc** an toàn.

## Tự tạo bộ lọc `.zplook` & gói dáng `.zppose`

- **Huấn luyện bộ lọc màu (`.zplook`)**: dùng `tools/train_zve10_look.py` (hỗ trợ `--cube` / `--xmp` / `--dcp` / `--pairs-dir`, tùy chọn `--warm-cube` + `--wb-telemetry` cho Stage 3 đa nhiệt độ màu) và đóng gói bằng `tools/pack_zplook.py bundle` (tối đa 64 mẫu/gói), chép vào `/ZVP/` trên thẻ SD. Chi tiết quy chuẩn thẻ màu 96 ô (sRGB/6500K) và ngưỡng kiểm định ΔE xem tại [`.agents/skills/zve10-look-train/SKILL.md`](.agents/skills/zve10-look-train/SKILL.md).
- **Tạo & đóng gói dáng mẫu (`.zppose`)**: tải sẵn hoặc gộp gói dáng trực tuyến tại [ZVP-Share](https://nolan2628.github.io/ZVP-Share/), hoặc tự tạo bằng cách **tạo nét vẽ 3D từ văn bản bằng AI**, **dùng AI vẽ lại dáng từ ảnh chân dung thật** (lọc sạch nền/bóng và mở rộng đủ 5 góc), tách nét cục bộ từ ảnh thật (`--from-photo`), hoặc dùng nét vẽ có sẵn (`#FFFFFF`, viền ngoài đen đậm + nét cấu trúc 3D xám nhạt); đóng gói bằng `tools/pack_pose_bundle.py pack` với hậu tố `_front / _diag / _side / _high / _low / _back`, kiểm tra `verify --upright` và giữ mỗi gói `<= 512 KiB` trong `/ZVP/POSES/`. Chi tiết mẫu prompt AI xem [`.agents/skills/zve10-pose-pack/SKILL.md`](.agents/skills/zve10-pose-pack/SKILL.md).

## Tải bản dựng sẵn hoặc biên dịch bản tiếng Việt

Bản tiếng Việt hiện có sẵn gói dựng sẵn trên **[GitHub Releases](https://github.com/nolan2628/ZVE10-Plugin/releases)** (`libzve10plugin-full-vi.so` / `libzve10plugin-lite-vi.so`); nếu muốn **tự chọn mô-đun tính năng**, hãy **Fork repo này** rồi dựng trực tuyến trên đám mây qua **Actions -> Custom Plugin Build** (**nghiêm cấm người dùng phổ thông biên dịch cục bộ; biên dịch cục bộ chỉ dành cho nhà phát triển**). Nếu bạn là nhà phát triển tự sửa mã nguồn và muốn biên dịch trên Linux hoặc WSL2, chuẩn bị môi trường ARM của dự án theo [hướng dẫn dành cho nhà phát triển](docs/developer-guide.en.md) (xem thêm [hướng dẫn sử dụng chi tiết](docs/user-guide.en.md)), rồi chạy các lệnh sau từ thư mục gốc của repo.

```sh
cmake -S . -B build-arm-vi -DCMAKE_TOOLCHAIN_FILE=cmake/zve10_arm_soft.cmake -DZVP_LANG_VI=ON
cmake --build build-arm-vi -j
```

Thư viện được tạo tại `build-arm-vi/libzve10plugin.so` (hoặc truyền `--so <đường_dẫn_file_release>` cho `probe_zve10_runtime.py`). Ba cỡ phông tiếng Việt đã có sẵn trong mã nguồn.

Để kiểm tra trên máy tính, chạy bộ kiểm thử chung và hai bộ kiểm thử giao diện.

```sh
cmake -S . -B build-host -DZVP_BUILD_HOST_TESTS=ON
cmake --build build-host -j
ctest --test-dir build-host --output-on-failure
```

### Cài đặt qua Android (Thử nghiệm)

- Yêu cầu quyền **Shizuku** hoặc **Root**.
- Đây là phương thức cài đặt thử nghiệm; xem hướng dẫn chi tiết và lưu ý tại **[xiguadoudou/ZV-E10-Installer](https://github.com/xiguadoudou/ZV-E10-Installer)**.
