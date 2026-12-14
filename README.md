# SmartLock — firmware V5, backend và dashboard

Repo này gồm backend Node.js/Express, dashboard web và firmware Arduino ESP32 V5 cho thiết bị `lock01`.

## Backend và dashboard

Yêu cầu Node.js 22 trở lên. Đặt các tệp riêng tư bên ngoài repo:

- `C:\SmartLock-Secrets\service-account.json`
- `C:\SmartLock-Secrets\tls\server.pem`
- `C:\SmartLock-Secrets\tls\server-key.pem`

Trong PowerShell tại thư mục repo, chạy `npm install` một lần rồi `.\start-backend-lan.ps1`. Mở dashboard tại `https://localhost:3001`. Máy tính và ESP32 phải cùng mạng; cho phép cổng TCP 3001 qua Windows Firewall nếu cần.

Rules Firebase dùng `database.rules.json`. Cần cấu hình Firebase project và service account riêng trước khi dùng dữ liệu thật.

## Firmware V5

Mở `arduino/SmartLock/SmartLock.ino` bằng Arduino IDE. Giữ nguyên toàn bộ thư mục sketch, bao gồm `.h`, `.cpp`, `data/bootstrap.json`, `partitions.csv` và `build_opt.h`. Dùng ESP32 Dev Module, ESP32 Arduino core 2.0.17 và các thư viện nêu trong `arduino/SmartLock/HUONG_DAN_CUA_V5.md`.

Bản GitHub có `arduino/SmartLock/DeviceConfig.example.h`. Trên máy cá nhân, sao chép file đó thành `DeviceConfig.h` rồi điền SSID/mật khẩu Wi-Fi, email/mật khẩu thiết bị, địa chỉ IPv4 backend và CA phù hợp:

```powershell
Copy-Item .\arduino\SmartLock\DeviceConfig.example.h .\arduino\SmartLock\DeviceConfig.h
```

`DeviceConfig.h` thật bị Git bỏ qua. Không đưa mật khẩu, service account hay khóa TLS lên GitHub. Không upload filesystem hoặc xóa flash khi cập nhật thiết bị đang dùng.

## Các thư mục chính

- `public/`: giao diện dashboard.
- `server.mjs`, `domain.mjs`: API, xác thực và nghiệp vụ backend.
- `arduino/SmartLock/`: sketch firmware V5.
- `database.rules.json`: Rules mẫu cho Realtime Database.
