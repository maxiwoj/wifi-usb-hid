// TFT_eSPI display configuration for the LILYGO T-Dongle-S3 (0.96" ST7735, 80x160).
//
// Used by the standard TFT_eSPI library (Arduino Library Manager / Bodmer's GitHub).
// ESP32 board support 3.3.6 puts the sketch folder first on the include path, so the
// library picks this file up instead of its own User_Setup.h. If yours does not, copy it to
// <Arduino sketchbook>/libraries/TFT_eSPI/User_Setup.h
//
// LILYGO's copy of TFT_eSPI already contains these settings and ignores this file.

#define USER_SETUP_INFO "WiFi USB HID - T-Dongle-S3"

// Required on ESP32-S3: without it TFT_eSPI 2.5.43 writes to a null SPI register
// address and the board crashes on the first display command.
#define USE_HSPI_PORT

// Display
#define ST7735_DRIVER
#define TFT_WIDTH  80
#define TFT_HEIGHT 160
#define ST7735_GREENTAB160x80  // 160x80 panel (BGR, inverted, 26 px offset)
#define TFT_RGB_ORDER TFT_BGR

// Pins (change these for other ESP32-S3 boards)
#define TFT_MISO -1  // Not connected
#define TFT_MOSI  3
#define TFT_SCLK  5
#define TFT_CS    4
#define TFT_DC    2
#define TFT_RST   1

// Fonts
#define LOAD_GLCD
#define LOAD_FONT2
#define LOAD_FONT4
#define LOAD_FONT6
#define LOAD_FONT7
#define LOAD_FONT8
#define LOAD_GFXFF
#define SMOOTH_FONT

// SPI speed
#define SPI_FREQUENCY       27000000
#define SPI_READ_FREQUENCY  20000000
#define SPI_TOUCH_FREQUENCY  2500000

#define DISABLE_ALL_LIBRARY_WARNINGS
