#pragma once

// Optional first-boot defaults for a board you flash yourself over USB.
// Copy this file to include/wifi_secrets.h (Git ignores that name). On first boot the
// values are saved on the board; after that they are changed in Settings → Connections,
// and later firmware (including GitHub releases, which are built without this file)
// keeps them. Without this file the board Wi-Fi password is "batterymonitor".

// Name of the car this board is in, e.g. "Audi SQ7" (up to 24 characters).
// #define CAR_NAME ""

// Board Wi-Fi (CarBatteryMonitor) password, 8-63 characters.
constexpr char AP_PASSWORD[] = "";

// Home Assistant over MQTT through a phone hotspot left in the car.
// Leave HOTSPOT_SSID or MQTT_HOST empty (or delete these lines) to turn it off.
// The broker must be reachable from the phone's mobile data, not only from home.
#define HOTSPOT_SSID ""
#define HOTSPOT_PASSWORD ""
#define MQTT_HOST ""        // e.g. "mqtt.example.com" or a public IP
#define MQTT_PORT 8883      // 8883 with MQTT_TLS 1, usually 1883 without
#define MQTT_TLS 1          // 1 = encrypted connection (recommended over the internet)
#define MQTT_USER ""
#define MQTT_PASSWORD ""
// With MQTT_TLS 1 the server certificate is not checked unless you add its CA:
// #define MQTT_CA_CERT "-----BEGIN CERTIFICATE-----\n...\n-----END CERTIFICATE-----\n"
// #define MQTT_BASE_TOPIC "car_battery"
