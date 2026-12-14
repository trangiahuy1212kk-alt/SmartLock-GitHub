#pragma once
// Không có service account hoặc tài khoản Admin trong firmware.
#ifndef SMARTLOCK_DOOR_SENSOR_ENABLED
// Door contact uses DOOR_PIN (GPIO13), INPUT_PULLUP; LOW=CLOSED.
#define SMARTLOCK_DOOR_SENSOR_ENABLED 1
#endif
#ifndef SMARTLOCK_CLOUD_ENABLED
#define SMARTLOCK_CLOUD_ENABLED 1
#endif
#ifndef SMARTLOCK_FINGERPRINT_ENABLED
#define SMARTLOCK_FINGERPRINT_ENABLED 1
#endif
#ifndef SMARTLOCK_LOCK_OUTPUT_ENABLED
#define SMARTLOCK_LOCK_OUTPUT_ENABLED 1
#endif
#ifndef SMARTLOCK_OLED_SH1106
#define SMARTLOCK_OLED_SH1106 0
#endif
#ifndef SMARTLOCK_RTC_DS3231
#define SMARTLOCK_RTC_DS3231 0
#endif
#ifndef SMARTLOCK_BUZZER_ACTIVE
#define SMARTLOCK_BUZZER_ACTIVE 1
#endif
constexpr int RFID_SS=5,RFID_RST=15,SPI_SCK=18,SPI_MISO=19,SPI_MOSI=23;
constexpr int OLED_SDA=21,OLED_SCL=22,RELAY_PIN=2;
constexpr int BUZZER_PIN=12,STATUS_LED=-1;
constexpr int DOOR_PIN=13,FP_RX=16,FP_TX=17;
constexpr uint32_t DOOR_SENSOR_DEBOUNCE_MS=40,DOOR_SENSOR_BOOT_STABLE_MS=400;
constexpr bool RELAY_ACTIVE_LOW=false; // Direct relay input: HIGH energizes; jumper must be H. Requires 3.3V-compatible IN.
constexpr const char* DEVICE_ID="lock01";
constexpr const char* WIFI_SSID="";
constexpr const char* WIFI_PASSWORD="";
constexpr const char* FIREBASE_API_KEY="AIzaSyBbYavbxzeNiKjQei23UWKMFPsRXAiVHuc";//đây là API key công khai đã dùng trong dashboard của dự án:
constexpr const char* DEVICE_EMAIL="";
constexpr const char* DEVICE_PASSWORD="";
// Optional certificate DNS identity for a backend reached by LAN IP (ESP32 core 2.x).
constexpr const char* BACKEND_TLS_NAME="localhost";
constexpr const char* BACKEND_URL="https://YOUR_PC_LAN_IP:3001"; // Set the computer IP on your current Wi-Fi network.
constexpr const char* ROOT_CA=""; // Paste the trusted backend/Firebase CA PEM here.
// Chỉ dùng HTTP LAN khi tự bật cờ này, không gửi token qua Internet bằng HTTP.
constexpr bool ALLOW_LAN_HTTP=false;
// Chỉ phục vụ chạy demo độc lập khi chưa đồng bộ. Không giả thời gian trong bản nghiệm thu.
constexpr int64_t DEMO_EPOCH_MS=0;
constexpr size_t MAX_CONFIG_BYTES=49152,MAX_EVENTS=512,MAX_COMMAND_JOURNAL=128;
constexpr uint32_t HTTP_TIMEOUT_MS=5000;


#ifndef SMARTLOCK_BOOT_TRACE
#define SMARTLOCK_BOOT_TRACE 0
#endif

