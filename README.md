# HƯỚNG DẪN DỰ ÁN ROBOT XIAOZHI T1 (ESP32-S3 N16R8)

Repository GitHub chính thức của bạn:
👉 **https://github.com/hoangnamdz1998-max/robot-xiaozhi-t1**

---

## PHIÊN BẢN CHÍNH THỨC HIỆN TẠI: v1.6.23 (`xiaozhi-esp32/main/boards/bread-compact-wifi`)

Đây là mã nguồn thực tế đã build ra firmware **Robot T1 v1.6.23** (`firmware_bin/robot_t1_merged.bin`, `robot_t1_xiaozhi.bin`) và cầu nối Bluetooth (`esp32_bt_bridge/`):
* **Màn hình OLED 4 chân (`I2C_NUM_0`, 128x64 SH1106):** `SDA = GPIO 41`, `SCL = GPIO 42`
* **Động cơ DRV8833:** Bánh trái `IN1 = GPIO 2`, `IN2 = GPIO 1` | Bánh phải `IN3 = GPIO 21`, `IN4 = GPIO 8`
* **Cảm biến khoảng cách VL53L0X (`I2C_NUM_1`):** `SDA = GPIO 40`, `SCL = GPIO 39`
* **Âm thanh I2S:** Mic INMP441 (`WS=4, SCK=5, DIN=6`), Loa MAX98357A (`DOUT=7, BCLK=15, LRCK=16`), BT Audio (`DOUT=18`)
* **UART1 sang ESP32 Bluetooth Bridge (`115200`):** `TX = GPIO 43` (-> `RX2=16`), `RX = GPIO 44` (<- `TX2=17`)
* **LED & Nút bấm:** `BOOT = GPIO 0`, `EYE_LED_1 = GPIO 10`, `EYE_LED_2 = GPIO 11`, `BUILTIN_LED = GPIO 48`

---

*(Phần hướng dẫn dưới đây là của nhánh `xiaozhi-esp32_vietnam` / board `robot-daydong-s3` cũ)*

Dự án này tích hợp trợ lý ảo AI **Xiaozhi (Tiểu Trí)** vào mô hình **Robot Xiaozhi T1** dùng vi điều khiển **ESP32-S3 (N16R8)**, điều khiển 2 động cơ qua mạch cầu H **DRV8833**, hiển thị biểu cảm màu động qua **MÀN HÌNH MÀU TFT 1.8 INCH (128x160) CHIP ST7735**, thu âm bằng **INMP441**, phát âm bằng **MAX98357A**, và đã tối ưu toàn bộ chân ngoại vi (loại bỏ MicroSD để dành chân SPI cho màn hình màu).

---

## 1. SƠ ĐỒ CHÂN KẾT NỐI (PINOUT CHUẨN)

### A. Màn hình màu TFT 1.8 inch (128x160 SPI Chip ST7735)
| Chân Module ST7735 (8 chân) | Chân ESP32-S3 | Chức năng & Chú thích |
|---|---|---|
| **GND** | **GND** | Nối Mass chung hệ thống |
| **VCC / VDD** | **3V3 (hoặc 5V)** | Nguồn nuôi màn hình (khuyến nghị 3.3V) |
| **SCL / SCK** | **GPIO 12** | SPI Clock (Xung nhịp hiển thị tốc độ cao) |
| **SDA / MOSI** | **GPIO 11** | SPI Data (Dữ liệu hình ảnh từ ESP32-S3) |
| **RES / RST** | **GPIO 13** | Chân Reset màn hình |
| **DC / A0** | **GPIO 14** | Chân chọn Lệnh (Command) / Dữ liệu (Data) |
| **CS** | **GPIO 10** | Chân Chip Select (Chọn chip SPI) |
| **BLK / LED** | **GPIO 21 (hoặc 3.3V)** | Đèn nền màn hình (nối GPIO 21 để điều khiển độ sáng, hoặc nối thẳng 3.3V) |

> 💡 **Mẹo nối dây:** Các chân **CS (10), SDA (11), SCL (12), RES (13), DC (14)** nằm LIỀN NHAU trên thanh header của ESP32-S3, rất thuận tiện để cắm bẹ cáp DuPont cái-cái thẳng hàng mà không bị chéo dây!

---

### B. Âm thanh I2S (Mic thu âm & Loa phát)
| Ngoại vi | Chân Module | Chân ESP32-S3 | Chú thích |
|---|---|---|---|
| **Mic INMP441** | **WS** | **GPIO 4** | Word Select (LRC) |
| | **SCK** | **GPIO 5** | Clock (BCLK) |
| | **SD** | **GPIO 6** | Data Out của Mic |
| | **VDD / GND** | **3V3 / GND** | Nối nguồn 3.3V |
| | **L/R** | **GND** | Chọn kênh Trái |
| **Loa MAX98357A** | **DIN** | **GPIO 7** | Data In của Loa |
| | **BCLK** | **GPIO 15** | Bit Clock |
| | **LRC** | **GPIO 16** | Left/Right Clock |
| | **VIN / GND** | **5V (hoặc 3V3) / GND** | Nguồn công suất |

---

### C. Điều khiển động cơ DRV8833
| Ngoại vi | Chân DRV8833 | Chân ESP32-S3 | Chú thích |
|---|---|---|---|
| **Motor Trái** | **IN1** | **GPIO 1** | Chiều tiến bánh trái |
| | **IN2** | **GPIO 2** | Chiều lùi bánh trái |
| **Motor Phải** | **IN3** | **GPIO 40** | Chiều tiến bánh phải |
| | **IN4** | **GPIO 39** | Chiều lùi bánh phải |
| **Nguồn DRV8833**| **VCC / GND** | **Pin 3.7V - 5V / GND** | Nguồn động cơ, chung Mass với ESP32-S3 |
| | **EEP / SLP** | **3V3** | Kéo lên 3.3V để bật IC công suất (không để lơ lửng) |

---

### D. Đèn LED, Cảm biến & Nút bấm
* **Đèn LED mắt:** Chân **GPIO 47** (điều khiển bật/tắt bằng giọng nói qua MCP).
* **Đèn LED trên bo (Built-in):** Chân **GPIO 48**.
* **Nút BOOT:** **GPIO 0** (nhấn để chuyển trạng thái nói chuyện / nhấn giữ reset Wi-Fi).
* **Màn hình OLED SSD1306/SH1106 (Dự phòng):** Chân SDA = **GPIO 41**, SCL = **GPIO 42**.
* **Thẻ nhớ MicroSD:** **ĐÃ LOẠI BỎ HOÀN TOÀN** để dành các chân GPIO 10..14 cho màn hình TFT SPI ST7735.

---

## 2. BIỂU CẢM MẶT ROBOT TANK DỄ THƯƠNG (MẶC ĐỊNH)

Màn hình hiển thị chính của Robot T1 được thiết lập mặc định theo hình mẫu Robot Tank:
* **Đôi mắt phát sáng Neon Cyan (`#00E5FF`):** Hình dáng to tròn bo góc dễ thương, có đốm sáng trắng lấp lánh (catchlight) ở góc trên bên phải mỗi con ngươi.
* **Má hồng 3 vạch (`#FF6B8B`):** 3 vạch gạch nhỏ xinh xắn ửng hồng dưới mỗi mắt.
* **Khuôn miệng mèo (`ω` / `:3`):** Nụ cười mèo cong hai bên màu trắng ngộ nghĩnh.
* **Hiệu ứng chớp mắt & ngó qua lại tự nhiên (Blinking & Looking Around):**
  * **Chớp mắt tự nhiên:** Tự động chớp mắt đơn hoặc chớp mắt kép tinh nghịch (double blink) sau mỗi 2.8 giây.
  * **Ngó qua ngó lại:** Đôi mắt tự động liếc mượt mà sang TRÁI hoặc sang PHẢI, dừng quan sát 0.8 giây rồi từ từ quay về chính giữa.
  * **Hiệu ứng đồng tử 3D:** Đốm sáng trắng (Catchlight) di chuyển đồng bộ theo hướng nhìn tạo chiều sâu ánh mắt như robot thật.
* **Biểu cảm đa dạng theo giọng nói AI:**
  * **Mặc định / Bình thường (`neutral`, `idle`):** Mắt to tròn Cyan, đốm sáng lấp lánh, má hồng, miệng mèo `ω`.
  * **Vui vẻ / Cười (`happy`, `laughing`):** Đôi mắt cười cong tít `^^`, má hồng rực rỡ, miệng cười tươi.
  * **Buồn / Khóc (`sad`, `crying`):** Mắt cụp xuống, miệng méo `~`.
  * **Tức giận (`angry`):** Mắt chuyển sang màu đỏ cam rực lửa `> <`.
  * **Ngạc nhiên (`surprised`):** Đôi mắt mở to tròn xoe, miệng mở to `O`.
  * **Buồn ngủ (`sleepy`):** Đôi mắt nhắm lại thành hai đường ngang `- -` thư giãn.
* **Phụ đề hội thoại:** Nằm gọn gàng ở cạnh dưới màn hình, tự động cuộn chữ mượt mà khi robot nói chuyện mà không hề che khuất đôi mắt của robot.

---

## 3. TRANG WEB CẤU HÌNH ĐỘNG CƠ, MÀN HÌNH & ĐỘ NHẠY "HI LILY"

Hệ thống tích hợp sẵn một **Web Server cấu hình nội bộ** (chạy tại cổng `8080`):
* Khi robot kết nối Wi-Fi, mở trình duyệt điện thoại hoặc máy tính truy cập:
  `http://<IP_ROBOT>:8080/`
* **Các tính năng trên giao diện web:**
  1. **Đảo chiều Bánh Trái / Phải / Đổi kênh Trái ↔ Phải:** Khắc phục nhanh tình trạng hàn ngược dây động cơ mà không cần tháo mỏ hàn.
  2. **Tùy chọn loại màn hình:**
     * `TFT ST7735 1.8" (Dọc 128x160 - Mặc định)`: Chế độ dọc chuẩn của màn hình.
     * `TFT ST7735 1.8" (Ngang 160x128)`: Dành cho robot thiết kế màn hình nằm ngang.
     * `OLED 0.96" SSD1306 (I2C)` & `OLED 1.3" SH1106 (I2C)`: Tùy chọn dự phòng nếu cắm lại màn OLED.
  3. **Đảo màu TFT (Invert Color):** Nếu màn hình hiển thị nền trắng thay vì đen (do phiên bản ST7735 vs ST7735S), chỉ cần tích ô này và Lưu.
  4. **Tối ưu gọi Wake Word ("Hi Lily") & Micro INMP441:**
     * **Độ nhạy đánh thức (`45%` / `55%` / `65%` / `75%`):** Mặc định `55%` (`DET_MODE_95` + AGC WakeNet) giúp gọi *"Hi Lily"* nhạy và ổn định hơn hẳn.
     * **Khuếch đại Mic INMP441 (`75%` / `100%` / `130%` / `160%`):** Tích hợp bộ lọc cắt DC offset & tiếng ù tần số thấp (~65Hz), cho phép tăng độ lợi mic khi đặt robot xa 1–2m.
  5. **Bàn phím Test động cơ:** Bấm Tiến, Lùi, Cua Trái, Cua Phải, Dừng lại trực tiếp trên web.
  6. **Lưu cấu hình:** Tự động ghi vào bộ nhớ Flash NVS và khởi động lại robot.

> Ngoài ra bạn có thể ra lệnh bằng giọng nói:
> * *"Robot đảo chiều bánh trái"*
> * *"Robot đảo chiều bánh phải"*
> * *"Đổi màn hình ngang"* hoặc *"Đổi màn hình dọc"*
> * *"Tăng độ nhạy gọi Hi Lily lên cao"* hoặc *"Giảm độ nhạy gọi Hi Lily"*

---

## 3. DANH SÁCH LỆNH GIỌNG NÓI ĐIỀU KHIỂN ROBOT (MCP TOOLS)

| Câu lệnh ví dụ của bạn | Công cụ MCP được gọi | Hành động của Robot |
|---|---|---|
| *"Robot tiến lên", "Đi thẳng nào"* | `self.robot.move_forward` | 2 bánh chạy tiến |
| *"Lùi lại", "Đi lùi"* | `self.robot.move_backward` | 2 bánh chạy lùi |
| *"Rẽ trái", "Quay sang trái"* | `self.robot.turn_left` | Bánh trái lùi, bánh phải tiến |
| *"Rẽ phải", "Quay sang phải"* | `self.robot.turn_right` | Bánh phải lùi, bánh trái tiến |
| *"Dừng lại", "Đứng yên"* | `self.robot.stop` | Ngắt toàn bộ động cơ |
| *"Nhảy múa đi", "Lắc lư nào"* | `self.robot.dance` | Lắc sang trái phải rồi dừng |
| *"Bật đèn", "Mở đèn mắt"* | `self.robot.light_on` | Bật LED GPIO 47 |
| *"Tắt đèn đi"* | `self.robot.light_off` | Tắt LED GPIO 47 |
| *"Đảo chiều bánh trái"* | `self.robot.invert_left_motor` | Đảo chiều motor trái trong NVS |
| *"Đảo chiều bánh phải"* | `self.robot.invert_right_motor` | Đảo chiều motor phải trong NVS |
| *"Đổi màn hình ngang"* | `self.robot.set_screen_type` | Cấu hình xoay màn hình 160x128 |
| *"Mở 1 bài nhạc thiếu nhi", "Mở nhạc buồn", "Mở nhạc remix"* | `self.music.play_song` | Tự chọn ngẫu nhiên & phát bài hát đúng chủ đề (không hỏi lại tên bài) |

---

## 4. HƯỚNG DẪN BUILD VÀ NẠP FIRMWARE BẰNG ESP-IDF

```powershell
# 1. Kích hoạt môi trường ESP-IDF (nếu dùng PowerShell trên Windows)
. C:\Users\X1\esp-idf\export.ps1

# 2. Vào thư mục mã nguồn
cd "d:\CODE\robot T1\xiaozhi-esp32_vietnam"

# 3. Chọn target ESP32-S3 và cấu hình board ROBOT_DAYDONG_S3
idf.py set-target esp32s3
idf.py build

# 4. Cắm cáp USB và nạp vào ESP32-S3
idf.py -p COMx flash monitor
```

---

## 5. BO ESP32 PHỤ: TỰ ĐỘNG PHÁT RA LOA BLUETOOTH NGOÀI (A2DP TRANSMITTER)

Để giải quyết vấn đề loa trên robot quá nhỏ, bo ESP32 thường được lập trình làm **Bộ phát Bluetooth Audio (A2DP Source)**:
* **Mã nguồn:** [esp32_bluetooth_transmitter.ino](file:///d:/CODE/robot%20T1/esp32_bluetooth_transmitter/esp32_bluetooth_transmitter.ino)
* **Nguyên lý:** Nhận toàn bộ âm thanh (tiếng nói AI Xiaozhi + Nhạc Online) từ ESP32-S3 qua I2S ➔ Tự động dò và kết nối không dây với Loa Bluetooth ngoài của bạn (JBL, Sony, Loa kéo, Soundbar...).
* **Sơ đồ nối dây giữa ESP32-S3 và ESP32 Thường:**
  * `ESP32-S3 GPIO 15 (BCLK)` ➔ `ESP32 GPIO 26`
  * `ESP32-S3 GPIO 16 (LRC)`  ➔ `ESP32 GPIO 25`
  * `ESP32-S3 GPIO 7 (DOUT)`  ➔ `ESP32 GPIO 22`
  * `GND` nối chung giữa 2 bo mạch!
