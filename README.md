# SmartLock — firmware V5, backend và dashboard

Repo này gồm backend Node.js, dashboard web và firmware Arduino ESP32 V5 cho thiết bị `lock01`.

## Backend và dashboard

Yêu cầu Node.js 22 trở lên. Đặt các tệp riêng tư bên ngoài repo:

- `C:\SmartLock-Secrets\service-account.json`
- `C:\SmartLock-Secrets\tls\server.pem`
- `C:\SmartLock-Secrets\tls\server-key.pem`

Chạy local: để service account và chứng thư TLS bên ngoài repo như danh sách trên; trong PowerShell chạy `npm install` một lần rồi `.\start-backend-lan.ps1`. Mở dashboard tại `https://localhost:3001`. Máy tính và ESP32 phải cùng mạng; cho phép cổng TCP 3001 qua Windows Firewall nếu cần.

Rules Firebase dùng `database.rules.json`. Cần cấu hình Firebase project và service account riêng trước khi dùng dữ liệu thật.

### Triển khai lên Cloud Run

`server.mjs` dùng HTTPS/cert riêng khi `LOCAL_TLS=1` (chế độ LAN). Khi biến này không đặt, backend chạy HTTP trên `PORT` do Cloud Run cấp; HTTPS được kết thúc ở Cloud Run. Không đặt `GOOGLE_APPLICATION_CREDENTIALS` tới file local trên Cloud Run: gán runtime service account có quyền Firebase Authentication và Realtime Database cần thiết để `applicationDefault()` sử dụng Application Default Credentials.

Kết nối repo với Cloud Run bằng **Continuously deploy from a repository**, chọn buildpack Node.js, thư mục build `/`, nhánh `main` và `npm start`. Chọn region gần database, ví dụ `asia-southeast1`. Cho phép request công khai ở tầng Cloud Run vì dashboard/ESP32 gửi Firebase ID token và backend xác thực từng API request. Thêm hostname Cloud Run vào Firebase Authentication → Authorized domains nếu đăng nhập báo domain chưa được phép.


Sau khi deploy, đặt `BACKEND_URL` trong `DeviceConfig.h` thành URL HTTPS `run.app`, `BACKEND_TLS_NAME` thành đúng hostname đó và `ROOT_CA` thành CA tin cậy cho chứng thư của endpoint. Nạp lại firmware sau khi đổi URL/CA. Đặt min instances bằng 0 lúc bắt đầu để hạn chế chi phí; nếu gặp độ trễ lúc khởi động, cân nhắc min instances bằng 1 và theo dõi phí.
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
