# SmartLock Door V5 — theo mã bạn gửi ngày 23/10/2026

Đây là bản sửa trên 13 tệp bạn cung cấp, không phải bản cũ 0.3.0. Giữ phần OLED native (kể cả né vùng ngang lỗi), linked-first fingerprint, worker PIN 60 giây, TLS/backend và cache/journal hiện có. PIN phải được gửi trong Tauth; kết quả KDF có thể trả sau trong timeout worker60s theo PIN_AUTH_SYNC_PATCH.md bạn gửi, không yêu cầu nhập lại yếu tố thứ hai sau khi hết Tauth. Không kết nối hoặc thay dữ liệu Firebase thật trong lúc tạo gói.

## Cách nạp bằng Arduino IDE

1. Sao lưu thư mục sketch đang dùng trên máy.
2. Trong repository, mở `arduino/SmartLock/SmartLock.ino`. Tệp .ino có tên khớp thư mục; các tệp .h/.cpp và build_opt.h phải nằm cùng thư mục sketch.
3. Board ESP32 Dev Module, core esp32 by Espressif Systems **2.0.17**, COM đang dùng. Thư viện: ArduinoJson 6.21.5, Keypad, MFRC522, Adafruit GFX, SSD1306, SH110X, Fingerprint Sensor Library, RTClib. Chấp nhận BusIO phụ thuộc.
4. Giữ bố cục phân vùng theo `partitions.csv` hiện tại (LittleFS ở 0x310000, dài 0xF0000, nhãn littlefs). Không đổi layout flash ở lần cập nhật này.
5. **Chỉ Upload firmware thông thường. Không Upload Filesystem, không Erase All Flash và không format LittleFS.** Giữ Erase All Flash Before Sketch Upload = Disabled. Gói không có filesystem mới: dùng cache đã provision trên thiết bị.
6. Serial Monitor 115200. Nếu cần, dùng BOOT/EN như lần nạp đã thành công.

`DeviceConfig.h` thật là cấu hình riêng của máy và bị Git bỏ qua. Bản public dùng `DeviceConfig.example.h`; điền thông tin kết nối và CA cục bộ, không chia sẻ mật khẩu. Driver khóa vẫn theo cấu hình gốc: GPIO2, RELAY_ACTIVE_LOW=false (HIGH mở), không tự đổi jumper relay hoặc nguồn phần cứng. Nếu thiết bị của bạn dùng driver khác phải đối chiếu đúng mạch trước cấp tải.

## Nối cảm biến cửa

Công tắc từ hai dây, khi gần nam châm thì tiếp điểm đóng:
- Một dây -> GND ESP32.
- Dây còn lại -> GPIO34.
- Điện trở **10 kΩ** từ GPIO34 -> **3V3**.
- Không cấp 5V/100V vào cảm biến ở sơ đồ này; 100V là giới hạn tiếp điểm công bố.
- GPIO34 input-only, không có pull-up nội.

Cờ SMARTLOCK_DOOR_SENSOR_ENABLED đã bật =1. Debounce 40ms, khởi động chờ tối thiểu 400ms kể từ mẫu đầu tiên, đồng thời mẫu cuối phải ổn định 40ms. Không có điện trở/dây chưa nối đúng có thể báo OPEN; không tắt cảm biến để giả định cửa đóng khi nghiệm thu.

## Hành vi đã sửa

- Door state từ cảm biến, lock output từ relay và accessSession là ba thông tin riêng.
- Chưa đọc được cửa ổn định: chặn xác thực/mở từ xa; không gửi heartbeat giả CLOSED.
- Khởi động lúc cửa đang mở: DOOR_OPEN_AT_BOOT, còi theo quy tắc an ninh tạm đến khi đóng. Không tự nhận đó là một phiên hợp lệ và không ghi FORCED_OPEN như thể đã quan sát thấy chuyển cạnh đột nhập.
- Cấp quyền, bật relay, tạo phiên; chưa mở cửa thì chưa đếm Tdoor.
- Mở trong thời gian chờ: giữ phiên, đếm **10 giây** từ trạng thái OPEN đã debounce.
- Nếu hết xung ban đầu mà cửa chưa mở: relay tắt; phiên chờ đến hết waitOpenMs (mặc định bằng thời lượng xung). Nếu cửa được xác nhận mở trong thời gian chờ, relay bật/giữ mở đến khi cảm biến xác nhận cửa đóng.
- Đóng trước 10 giây: kết thúc phiên, không cảnh báo mở lâu.
- Đủ 10 giây: DOOR_HELD_OPEN đúng một lần, state ALARM; còi kêu liên tục tối đa 10 giây hoặc đóng thì tắt sớm.
- Còi hết mà cửa vẫn mở: trạng thái vẫn ALARM/DOOR_HELD_OPEN, không báo lặp; đóng mới kết thúc phiên.
- Mở không có phiên: FORCED_OPEN. Còi hiện tạm đến khi đóng, vì quy tắc này chưa được chốt riêng.
- Đóng cửa không xóa lockout hoặc fault. Lockout có cờ/timer riêng, vẫn tính thời gian khi bị cảnh báo cửa che trạng thái enum.
- Có timer esp_timer riêng cắt đầu ra relay; timer khác giới hạn còi held-open, giảm phụ thuộc vào I/O lưu trữ/mạng. OS/tải điện thực tế vẫn phải nghiệm thu, không phải bảo đảm thời gian cứng cho phần cứng chưa đo.
- Không tác vụ mới nào quét toàn bộ /events mỗi vòng lặp; giữ bản tối ưu count-once/readdir bạn đã có.

## Ba thời gian KHÁC NHAU

| Thông số | Cách áp dụng |
|---|---|
| Tdoor | Cố định theo quyết định người dùng: 10.000ms |
| Còi held-open | Tối đa 10.000ms từ lúc bắt đầu cảnh báo |
| Xung relay | Theo unlockSeconds (mặc định cũ 5s). Nếu cửa mở hợp lệ trong thời gian chờ, relay giữ mở đến lúc cửa đóng; nếu không, relay tắt theo xung |
| Chờ mở cửa | Giữ hành vi cũ: bằng unlockSeconds nếu chưa có trường waitForOpenSeconds |

Code hỗ trợ `settings.waitForOpenSeconds` 1..120s độc lập nếu sau này backend trả trường đó. Không tự thêm giá trị giả vào database. Xung đã bắt đầu và thời gian chờ của phiên đang chạy được chụp tại lúc cấp quyền, nên cập nhật cấu hình không kéo dài phiên đó. Xung 0,5s từng dùng test không được tự áp đặt lên mọi cấu hình.

Khi cảm biến xác nhận mở tại hoặc sau hạn chờ mà chưa có lần mở trước đó, phiên hết hạn và mở đó bị xem là không có quyền. Thời gian tính theo mốc cảm biến đã debounce.

## Đồng bộ thông số trên dashboard

Firmware này thực thi Tdoor=10s kể cả snapshot cũ còn 30s. Nếu khác, Serial in:
`DOOR_POLICY_OVERRIDE: version=... requested=30s effective=10s; update dashboard settings to 10s`
Không sửa/xóa cache của bạn để đổi mặc định. Không giả tăng appliedVersion.

Trên dashboard: Thông số hệ thống -> thời gian cửa mở lâu -> nhập **10 giây** -> Lưu. Dùng API lưu thông số hiện có để version tăng nguyên tử; đợi CONFIG_APPLIED. Nếu form đang hiển thị giá trị khác thì cần cập nhật, không chỉ sửa giá trị mặc định trong code server.

Bạn chưa gửi backend/dashboard hiện tại nên gói này KHÔNG sửa các tệp web/server. Nếu backend dùng bản cũ, cần đổi mặc định doorHeldOpenSeconds từ30->10 trong backend và form, giữ validation/range và tăng version qua thao tác lưu. Không nhập lại toàn bộ database. appliedVersion tiếp tục là phiên bản snapshot gốc, còn Tdoor10s là policy cứng cục bộ đã công khai qua cảnh báo Serial.

Heartbeat giữ các trường cũ để tương thích, thêm `lockOutputState=ON/OFF`, `lockFeedbackAvailable=false`, `doorHeldOpenSeconds=10`. Backend cũ có thể bỏ qua các trường thêm; UI hiện tại có thể vẫn ghi LOCKED/UNLOCKED cho đầu ra. Muốn hiển thị chính xác cần backend/UI giữ và ghi nhãn “Đầu ra mở khóa”, không gọi đó là cảm biến chốt. Chưa có cảm biến chốt nên không chứng minh chốt đã gài.

## Kiểm tra ngắn trên thiết bị

Ban đầu tháo tải khóa khỏi tiếp điểm, để nam châm sát cảm biến:
1. Khởi động: thấy DOOR_SENSOR_READY ... CLOSED, không tự hút relay.
2. Cấp quyền rồi mở cửa: sau hết xung relay, không FORCED_OPEN.
3. Đóng cửa trước10s: không DOOR_HELD_OPEN.
4. Cấp quyền mới, mở >10s: còi kêu liên tục tối đa 10 giây. Đóng trong lúc còi: tắt ngay sau debounce.
5. Lần khác giữ mở >20s: còi hết sau một đợt10s, không kêu lại, cửa vẫn OPEN.
6. Đóng rồi mở không xác thực: FORCED_OPEN.
7. Kiểm tra một lần offline và một lần lockout: giám sát cửa vẫn chạy, đóng không xóa thời gian lockout.

Mẫu thời gian: mở tại t=0, cảnh báo tại t≈10s, tự hết còi tại t≈20s nếu cửa vẫn mở. Tất cả mốc cửa tính từ tín hiệu ổn định, có độ trễ xử lý thực tế.

## Kiểm tra đã thực hiện

Xem BUILD_REPORT.md và `tests/door_core_test.cpp`. Test native mô phỏng clock/hooks và tín hiệu cảm biến, không dùng cảm biến/relay thật, không gọi Firebase. Không tự ghi PASS cho phần cứng của bạn.
