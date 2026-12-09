# IOT 261 - Smart Environment Monitoring & Control

Hệ thống IoT giám sát môi trường và điều khiển thiết bị thông minh,
sử dụng ESP32-S3, TinyML, ESP-NOW, MQTT và nền tảng CoreIOT.

![ESP32](https://img.shields.io/badge/Hardware-ESP32--S3-blue)
![PlatformIO](https://img.shields.io/badge/Framework-PlatformIO-orange)
![Python](https://img.shields.io/badge/Gateway-Python-green)
![MQTT](https://img.shields.io/badge/Protocol-MQTT-purple)
![TinyML](https://img.shields.io/badge/AI-TinyML-red)

## 1. Giới thiệu

Đề tài xây dựng hệ thống IoT có khả năng:

- Thu thập nhiệt độ và độ ẩm từ cảm biến DHT20.
- Xử lý dữ liệu bằng bộ lọc trung bình trượt.
- Phân loại môi trường bằng mô hình TinyML.
- Điều khiển quạt tự động hoặc thủ công.
- Giao tiếp không dây giữa hai ESP32 bằng ESP-NOW.
- Thu thập và phân phối dữ liệu thông qua IoT Gateway local.
- Giám sát và điều khiển từ xa trên CoreIOT.
- Giám sát và điều khiển trên Dashboard local.
- Lưu lịch sử dữ liệu và sự kiện bằng SQLite.

## 2. Kiến trúc hệ thống

```mermaid
flowchart TD
    Cloud["CoreIOT Cloud Dashboard"]
    Local["Local Web Dashboard"]
    Gateway["TinyGateway.py"]
    Broker["TinyBroker.py - MQTT Broker"]
    DB[("SQLite Database")]
    ESP1["ESP32_001 - YoloUNO"]
    ESP2["ESP32_002 - Fan Node"]
    DHT["DHT20 Sensor"]
    AI["TinyML Inference"]
    LCD["LCD Display"]
    WEB["ESP32 Webserver"]
    Relay["Relay"]
    Fan["DC Fan"]

    Cloud <-->|"MQTT Gateway API / RPC"| Gateway
    Gateway <-->|MQTT| Broker
    Local <-->|MQTT| Broker
    Local --> DB
    Broker <-->|Wi-Fi MQTT| ESP1
    ESP1 <-->|"ESP-NOW Command / Feedback"| ESP2

    DHT --> ESP1
    ESP1 <--> AI
    ESP1 --> LCD
    ESP1 <--> WEB
    ESP2 --> Relay
    Relay --> Fan
```

## 3. Phần cứng

| Thiết bị | Chức năng |
|---|---|
| YoloUNO ESP32-S3 | Thiết bị xử lý trung tâm |
| ESP32-S3 | Thiết bị điều khiển quạt |
| DHT20 | Đo nhiệt độ và độ ẩm |
| LCD | Hiển thị thông tin môi trường |
| LED | Hiển thị và điều khiển trạng thái |
| Relay | Đóng/ngắt nguồn quạt |
| Quạt DC | Thiết bị chấp hành |
| Laptop | MQTT Broker, IoT Gateway, Local Dashboard |
| Nguồn USB 5V | Cấp nguồn ESP32 Fan Node |

### Cấu hình kết nối

| Thông số | Giá trị sử dụng |
|---|---|
| YoloUNO Serial | COM16 |
| Fan Node Serial khi nạp code | COM11 |
| Baud rate | 115200 |
| ESP-NOW Channel | 6 |
| DHT20 SDA | GPIO11 |
| DHT20 SCL | GPIO12 |
| Fan Relay | GPIO4 |
| MQTT Local Port | 1883 |
| Dashboard Local Port | 5000 |

COM Port, địa chỉ IP và Wi-Fi Channel có thể thay đổi
tùy môi trường triển khai.

## 4. Chức năng hệ thống

### 4.1. Thu thập và xử lý cảm biến

- Thu thập nhiệt độ và độ ẩm.
- Lọc trung bình trượt 10 mẫu.
- Hiển thị dữ liệu RAW và AVG.
- Phân loại mức nhiệt độ và độ ẩm.
- Sử dụng hysteresis để hạn chế thay đổi trạng thái liên tục.

### 4.2. TinyML

Mô hình AI được triển khai trực tiếp trên YoloUNO.

Đầu vào:

- Nhiệt độ.
- Độ ẩm.

Đầu ra:

| Class | Ý nghĩa |
|---|---|
| COLD | Môi trường lạnh |
| NEUTRAL | Môi trường bình thường |
| HOT | Môi trường nóng |

Hệ thống hiển thị kết quả phân loại, confidence
và thời gian inference.

### 4.3. Chế độ hoạt động

| Chế độ cảm biến | Mô tả |
|---|---|
| REAL | Sử dụng dữ liệu DHT20 thực tế |
| TEST | Sử dụng dữ liệu thử nghiệm từ Webserver |

| Chế độ quạt | Mô tả |
|---|---|
| AUTO | Điều khiển dựa trên kết quả TinyML |
| MANUAL | Điều khiển trực tiếp bởi người dùng |

Trong chế độ AUTO:

- HOT: bật quạt.
- NEUTRAL: tắt quạt.
- COLD: tắt quạt.

### 4.4. ESP-NOW

Hai ESP32 giao tiếp trực tiếp thông qua ESP-NOW.

YoloUNO gửi lệnh điều khiển đến Fan Node.
Fan Node thực thi lệnh và phản hồi trạng thái relay.

| Giá trị | Ý nghĩa |
|---|---|
| 0x00 | Lệnh tắt quạt |
| 0x01 | Lệnh bật quạt |
| 0xA0 | Phản hồi relay OFF |
| 0xA1 | Phản hồi relay ON |

Hệ thống định kỳ đồng bộ trạng thái và phát hiện
khi thiết bị quạt mất kết nối.

Phản hồi xác nhận trạng thái điều khiển relay,
không phải phép đo tốc độ quay của quạt.

### 4.5. IoT Gateway

IoT Gateway được triển khai bằng Python trên laptop.

- TinyBroker.py: MQTT Broker local.
- TinyGateway.py: kết nối MQTT local với CoreIOT.
- dashboard.py: giao diện giám sát và điều khiển local.

Gateway thực hiện:

- Thu thập telemetry từ thiết bị.
- Đăng ký thiết bị con trên CoreIOT.
- Chuyển tiếp dữ liệu lên Cloud.
- Tiếp nhận RPC từ CoreIOT.
- Phân phối lệnh điều khiển xuống thiết bị.
- Theo dõi trạng thái kết nối của hai ESP32.

### 4.6. Quản lý nhiều thiết bị

| Thiết bị CoreIOT | Vai trò |
|---|---|
| ESP32_001_Gateway | Sensor Node và TinyML |
| ESP32_002_Gateway | Fan Node |

Fan Node được quản lý dựa trên phản hồi ESP-NOW
thực tế, không yêu cầu kết nối Internet trực tiếp.

### 4.7. Dashboard local

Dashboard được xây dựng bằng Flask, HTML, CSS và JavaScript.

Các chức năng:

- Hiển thị nhiệt độ và độ ẩm.
- Hiển thị kết quả TinyML.
- Giám sát trạng thái hai ESP32.
- Điều khiển FAN ON, FAN OFF và AUTO.
- Hiển thị biểu đồ lịch sử.
- Lưu dữ liệu và sự kiện bằng SQLite.
- Đồng bộ trạng thái thiết bị với CoreIOT thông qua Gateway.

Dashboard local không phụ thuộc kết nối Cloud,
miễn là MQTT Broker và mạng local vẫn hoạt động.

## 5. Cấu trúc thư mục

```text
IOT_261/
├── include/
│   ├── espnow_control.h
│   ├── local_mqtt.h
│   └── ...
├── src/
│   ├── main.cpp
│   ├── espnow_control.cpp
│   ├── local_mqtt.cpp
│   ├── coreiot.cpp
│   └── ...
├── fan_node/
│   ├── platformio.ini
│   └── src/
│       └── main.cpp
├── gateway/
│   ├── TinyBroker.py
│   ├── TinyGateway.py
│   ├── dashboard.py
│   ├── requirements.txt
│   ├── .env              # Local configuration
│   └── iot_history.db    # Automatically generated
├── platformio.ini
├── .gitignore
└── README.md
```

## 6. Công nghệ sử dụng

| Công nghệ | Mục đích |
|---|---|
| ESP32-S3 | Embedded IoT |
| Arduino Framework | Firmware development |
| PlatformIO | Build và upload firmware |
| FreeRTOS | Quản lý các tác vụ |
| TinyML | Edge AI inference |
| ESP-NOW | Giao tiếp giữa thiết bị |
| MQTT | Truyền dữ liệu IoT |
| Python | IoT Gateway |
| Flask | Local Web Dashboard |
| SQLite | Lưu trữ dữ liệu |
| CoreIOT | Cloud IoT Platform |

## 7. Cài đặt

### 7.1. Yêu cầu môi trường

- Windows 10/11.
- Visual Studio Code.
- PlatformIO IDE.
- Python tương thích với requirements.txt.
- Git.
- Hai board ESP32-S3.

### 7.2. Cài đặt Python Gateway

Mở Terminal tại thư mục gốc project.

```powershell
python -m venv gateway\.venv

.\gateway\.venv\Scripts\python.exe -m pip install -r gateway\requirements.txt
```

### 7.3. Cấu hình CoreIOT Gateway

Tạo file gateway/.env với nội dung:

```env
COREIOT_GATEWAY_TOKEN=YOUR_GATEWAY_ACCESS_TOKEN
```

Thay YOUR_GATEWAY_ACCESS_TOKEN bằng token của Gateway
được tạo trên CoreIOT.

Không đưa token hoặc file .env lên GitHub.

### 7.4. Cấu hình mạng

- Kết nối laptop và YoloUNO vào cùng mạng Wi-Fi.
- Kiểm tra IPv4 của laptop bằng lệnh ipconfig.
- Cập nhật BROKER_IP trong src/local_mqtt.cpp nếu cần.
- Đảm bảo TCP port 1883 được phép trong Windows Firewall
  trên mạng tin cậy.
- Kiểm tra Wi-Fi Channel của YoloUNO.
- Fan Node phải sử dụng cùng Wi-Fi Channel.
- Nếu thay board, cập nhật địa chỉ MAC của hai ESP32
  trong firmware ESP-NOW.

## 8. Build và upload firmware

### 8.1. YoloUNO

```powershell
& "$env:USERPROFILE\.platformio\penv\Scripts\pio.exe" run -t upload --upload-port COM16
```

### 8.2. ESP32 Fan Node

```powershell
& "$env:USERPROFILE\.platformio\penv\Scripts\pio.exe" run -d fan_node -t upload --upload-port COM11
```

### 8.3. Serial Monitor

```powershell
& "$env:USERPROFILE\.platformio\penv\Scripts\pio.exe" device monitor -p COM16 -b 115200
```

Sau khi nạp firmware, Fan Node có thể sử dụng nguồn
USB riêng mà không cần kết nối laptop.

## 9. Khởi động hệ thống

Mở các Terminal tại thư mục gốc IOT_261.

### Terminal 1 - MQTT Broker

```powershell
.\gateway\.venv\Scripts\python.exe gateway\TinyBroker.py
```

### Terminal 2 - CoreIOT Gateway

```powershell
.\gateway\.venv\Scripts\python.exe gateway\TinyGateway.py
```

### Terminal 3 - Local Dashboard

```powershell
.\gateway\.venv\Scripts\python.exe gateway\dashboard.py
```

### Terminal 4 - Serial Monitor

```powershell
& "$env:USERPROFILE\.platformio\penv\Scripts\pio.exe" device monitor -p COM16 -b 115200
```

Serial Monitor chỉ phục vụ kiểm tra và demo,
không bắt buộc để hệ thống hoạt động.

### Truy cập giao diện

| Giao diện | Địa chỉ |
|---|---|
| ESP32 Webserver | Địa chỉ STA IP trong Serial Monitor |
| Local Dashboard | http://127.0.0.1:5000 |
| CoreIOT Cloud | https://app.coreiot.io |

## 10. MQTT Communication

### MQTT Topics

| Topic | Chức năng |
|---|---|
| iot/ESP32_001/telemetry | Dữ liệu thiết bị local |
| iot/ESP32_001/fan/set | Lệnh điều khiển quạt |
| v1/gateway/connect | Đăng ký thiết bị Cloud |
| v1/gateway/disconnect | Ngắt kết nối thiết bị Cloud |
| v1/gateway/telemetry | Gửi dữ liệu lên Cloud |
| v1/gateway/rpc | RPC hai chiều |

### Ví dụ Telemetry

```json
{
  "sensor_valid": true,
  "temperature": 48,
  "humidity": 90,
  "sensor_mode": "test",
  "ai_valid": true,
  "comfort": "HOT",
  "confidence": 98.77,
  "fan_mode": "AUTO",
  "fan_requested": true,
  "fan_online": true,
  "fan_state": true
}
```

### RPC Control

RPC method: setFanCommand

| Parameters | Command |
|---|---|
| 1 hoặc true | FAN ON |
| 0 hoặc false | FAN OFF |
| 2 | AUTO |

Ví dụ:

```json
{
  "method": "setFanCommand",
  "params": 1
}
```

### Test MQTT Local

```powershell
function Fan($command) {
    .\gateway\.venv\Scripts\python.exe -c "import sys; from paho.mqtt.publish import single; single('iot/ESP32_001/fan/set', sys.argv[1], qos=1, hostname='127.0.0.1', port=1883)" $command
}

Fan ON
Fan OFF
Fan AUTO
```

## 11. Kịch bản Demo

### Demo 1 - Cảm biến

- Chuyển sang REAL MODE.
- Hiển thị nhiệt độ và độ ẩm.
- Quan sát dữ liệu RAW, AVG và LCD.

### Demo 2 - TinyML

- Chuyển sang TEST MODE.
- Thay đổi dữ liệu nhiệt độ và độ ẩm.
- Quan sát kết quả phân loại.
- Chuyển quạt sang AUTO.
- Kiểm tra phản ứng của quạt theo kết quả AI.

### Demo 3 - ESP-NOW

- Cấp nguồn riêng cho Fan Node.
- Gửi lệnh ON và OFF.
- Quan sát phản hồi trên YoloUNO.

### Demo 4 - CoreIOT

- Kiểm tra hai thiết bị trên CoreIOT.
- Quan sát telemetry.
- Điều khiển quạt bằng RPC.
- Kiểm tra RuleChain và Notification.

### Demo 5 - Local Dashboard

- Truy cập localhost:5000.
- Giám sát nhiệt độ, độ ẩm và TinyML.
- Điều khiển ON, OFF và AUTO.
- Quan sát biểu đồ và lịch sử sự kiện.
- Kiểm tra đồng bộ trạng thái với CoreIOT.

### Demo 6 - Hoạt động độc lập

- Dừng TinyGateway.py.
- Giữ MQTT Broker và mạng local.
- Kiểm tra Dashboard local vẫn điều khiển được quạt.
- Khởi động lại Gateway để tiếp tục gửi dữ liệu lên Cloud.

### Demo 7 - Phát hiện mất kết nối

- Ngắt nguồn Fan Node.
- Quan sát trạng thái Offline sau thời gian timeout.
- Cấp nguồn lại.
- Kiểm tra thiết bị khôi phục kết nối.

## 12. Đối chiếu tiêu chí bài tập lớn

| Tiêu chí | Nội dung | Tiến độ |
|---|---|---|
| T04 | TinyML trên thiết bị | Đã triển khai |
| T05 | Thu thập, train và export model | Đã triển khai |
| T06 | ESP-NOW | Đã triển khai |
| T07 | Webserver trên ESP32 | Đã triển khai |
| T08 | Gateway thu thập và phân phối lệnh | Đã triển khai |
| T09 | AI trên Gateway local | Hướng phát triển |
| T10 | Dashboard trên Gateway local | Đã triển khai |
| T11 | Dashboard CoreIOT | Đã triển khai |
| T12 | RuleChain | Cần xác nhận minh chứng |
| T13 | Notification | Cần xác nhận minh chứng |
| T14 | OTA Firmware | Hướng phát triển |
| T15 | Đồng bộ Gateway Cloud và Local | Đã đồng bộ dữ liệu và điều khiển, cần xác nhận yêu cầu cấu hình |

Bảng trên mô tả tiến độ kỹ thuật,
không thay thế kết quả nghiệm thu của giảng viên.

## 13. Xử lý lỗi thường gặp

| Hiện tượng | Cách kiểm tra |
|---|---|
| COM16 Access Denied | Đóng Serial Monitor đang sử dụng cổng |
| MQTT rc=-2 | Kiểm tra Broker, IP laptop và Firewall |
| ESP-NOW Delivery Failed | Kiểm tra nguồn, MAC và Wi-Fi Channel |
| DHT20 Not Found | Kiểm tra nguồn và dây I2C |
| Fan Node Offline | Kiểm tra nguồn và phản hồi ESP-NOW |
| HOT nhưng quạt OFF | Kiểm tra chế độ AUTO/MANUAL |
| Dashboard không hiển thị dữ liệu | Kiểm tra Broker và telemetry |
| CoreIOT không điều khiển được | Kiểm tra Gateway RPC và thiết bị đích |

## 14. Bảo mật và giới hạn

- Không lưu access token trong mã nguồn công khai.
- Không commit file .env.
- Không commit môi trường Python hoặc file build.
- Dashboard local chỉ truy cập qua localhost.
- MQTT local sử dụng trong môi trường mạng demo tin cậy.
- Hệ thống hiện tại là mô hình học tập, chưa phải hệ thống production.
- Đồng bộ cấu hình Connector, MQTT TLS, xác thực và OTA
  là các hướng nâng cấp.

## 15. Hướng phát triển

- AI inference trên IoT Gateway laptop.
- Đồng bộ cấu hình Gateway từ Cloud.
- OTA firmware.
- Bổ sung nhiều Sensor Node và Actuator Node.
- Nâng cấp cơ chế bảo mật MQTT.
- Tối ưu lưu trữ và phân tích dữ liệu lịch sử.

---

IOT 261 - Smart Environment Monitoring & Control

ESP32-S3 | TinyML | ESP-NOW | MQTT | CoreIOT | Flask


## Hình ảnh kết quả thực hiện

### 1. Webserver trên YoloUNO - T07, T04

Giao diện giám sát môi trường, TinyML, REAL/TEST,
điều khiển LED và cấu hình Wi-Fi AP/STA.

![ESP32 Webserver](docs/images/esp32-webserver.webp)

### 2. Local IoT Gateway Dashboard - T10, N06

Giám sát dữ liệu MQTT, điều khiển quạt MANUAL/AUTO,
quản lý thiết bị, biểu đồ và lịch sử sự kiện SQLite.

![Local Dashboard](docs/images/local-dashboard.webp)

### 3. CoreIOT Dashboard - T11, T12

Giám sát môi trường, biểu đồ, điều khiển từ xa
và quản lý cảnh báo trên CoreIOT.

![CoreIOT Dashboard](docs/images/coreiot-dashboard.webp)

