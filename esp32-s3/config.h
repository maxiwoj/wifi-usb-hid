#ifndef CONFIG_H
#define CONFIG_H

// Preferences namespace for WiFi credentials (ESP32 uses Preferences instead of EEPROM)
#define PREFS_NAMESPACE "wifi-hid"
#define MAX_SSID_LEN 32
#define MAX_PASS_LEN 64
#define MAX_WIFI_NETWORKS 5

// LittleFS settings for script storage
#define MAX_SCRIPT_NAME_LEN 32

// WiFi AP settings 
#define AP_SSID "USB-HID-Setup"
#define AP_PASS "HID_M4ster"
// mDNS hostname (device reachable at http://<hostname>.local on supporting networks)
#define MDNS_HOSTNAME "wifi-hid"

// Web Authentication settings
#define WEB_AUTH_USER "admin"
#define WEB_AUTH_PASS "WiFi_HID!826"

// HTTPS Settings
// WARNING: HTTPS uses significant memory
// Only enable if you have sufficient free memory
// Set to 1 to enable HTTPS on port 443, 0 to disable (HTTP only on port 80)
#define ENABLE_HTTPS 0

// WiFi connection timeout
#define WIFI_TIMEOUT 10000

// ST7735 LCD Display settings (0.96" IPS LCD - typically 80x160 pixels)
// This board uses ST7735 controller, NOT SSD1306 OLED
#define SCREEN_WIDTH 80
#define SCREEN_HEIGHT 160
#define DISPLAY_ROTATION 1  // 0=0°, 1=90°, 2=180°, 3=270° (adjust for your orientation)

// Display pins and driver are NOT configured here: they belong to the TFT_eSPI library.
// See User_Setup.h and "Step 3" in README.md.

// ===== SD Card Pins (SD_MMC) =====
#define SD_MMC_D0   14
#define SD_MMC_D1   17
#define SD_MMC_D2   21
#define SD_MMC_D3   18
#define SD_MMC_CLK  12
#define SD_MMC_CMD  16

// USB HID settings for ESP32-S3
#define USB_HID_ENABLED 1  // ESP32-S3 has full USB HID support
#define SERIAL_BAUD 115200 // USB Serial baud rate

#endif //CONFIG_H
