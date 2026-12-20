# smart-room-esp8266

Smart Room IoT monitoring and security system powered by **NodeMCU ESP8266 (12E/v2)**, featuring both:
- A **local on-device PWA dashboard** served directly from ESP8266 `PROGMEM` over Wi-Fi (`http://192.168.0.117` / `http://smartroom.local`).
- A **live cloud dashboard on Vercel** synced every 3 seconds over HTTPS so you can monitor and control the room from anywhere (including mobile data).

## Verified Hardware Pinout
| Component | NodeMCU Pin | GPIO | Status |
|---|---|---|---|
| DHT11 / DHT22 (Temp & Humidity) | `D4` (auto-detects free pins on boot) | `GPIO2` | Check sensor wire order (`G`/`3V`/`D4` → `-`/`+`/`OUT`) |
| MQ Gas / Smoke Sensor | `A0` | `ADC0` | Verified live |
| HC-SR04 Ultrasonic `TRIG` | `D6` | `GPIO12` | Verified live |
| HC-SR04 Ultrasonic `ECHO` | `D5` | `GPIO14` | Verified live |
| Buzzer | `D1` (changeable via Web UI & saved in EEPROM) | `GPIO5` | Connect buzzer `+` to `D1`, `-` to `GND` |

## Setup (`SmartRoom/secrets.h`)
Wi-Fi credentials are kept out of Git. Copy `SmartRoom/secrets.example.h` to `SmartRoom/secrets.h` and fill in your 2.4 GHz network details:

```cpp
#pragma once
const char* WIFI_SSID     = "YOUR_WIFI_SSID";
const char* WIFI_PASSWORD = "YOUR_WIFI_PASSWORD";
```

## API Endpoints (Local ESP8266 & Vercel Cloud)
- `GET /api/status` — live sensor, alert, Wi-Fi, threshold, pin config, and uptime JSON
- `POST /api/telemetry` *(Vercel cloud)* — ESP8266 pushes sensor snapshots every 3 s and receives queued commands
- `GET|POST /api/security?armed=1|0` — arm/disarm ultrasonic intrusion alarm
- `GET|POST /api/buzzer?action=mute|test` — mute active alarm or trigger 2-beep test
- `GET|POST /api/threshold?gas=VALUE&dist=VALUE` — tune gas (`50–1000`) and distance (`5–400` cm) thresholds
- `GET|POST /api/buzzer-config?pin=D1&mode=tone&test=1` — select and persist buzzer pin (`D0`–`D4`, `D7`, `D8`) and mode (`tone`, `high`, `low`)

## Deploy to Vercel
```bash
npm install
vercel --prod
```

## Flash Firmware
Open `SmartRoom/SmartRoom.ino` in Arduino IDE (or `arduino-cli` with `esp8266:esp8266:nodemcuv2`), ensure `DHT sensor library` and `Adafruit Unified Sensor` are installed, update `CLOUD_TELEMETRY_URL` if needed, and upload.
