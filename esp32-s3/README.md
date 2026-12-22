# WiFi USB HID Control - ESP32-S3 with ST7735 LCD

![Logo](../docs/resource/logo.bmp)

This is an all-in-one implementation of the WiFi USB HID Control project for **ESP32-S3 boards** with a built-in 
**0.96" ST7735 IPS LCD display**. This single board combines all features that previously required two separate boards (Pro Micro + NodeMCU).

## Hardware Specifications

![Lilygo T-Dongle-S3](../docs/resource/lilygo-t-dongle.jpeg)
*Lilygo T-Dongle-S3*

- **Board**: ESP32-S3 Dongle / T-Dongle-S3
- **Chip**: ESP32-S3R8 (with 8MB PSRAM)
- **Display**: 0.96" IPS LCD with ST7735 controller
- **Resolution**: 80x160 pixels (portrait) or 160x80 (landscape)
- **Interface**: SPI (for display)
- **USB**: Native USB OTG with HID support

### Compatible Boards
- [LILYGO T-Dongle-S3](https://lilygo.cc/en-us/products/t-dongle-s3) (supports microSD card for script storage)
- ESP32-S3 Development Board with ST7735 LCD
- Other ESP32-S3 boards with 0.96" ST7735 display (may require pin adjustments)

### SD Card Support
The LILYGO T-Dongle-S3 includes a microSD card slot. This project supports loading scripts directly from the SD card. 
If an SD card is present, the device will prioritize files on the SD card over the internal LittleFS storage. 
You can simply copy your `.txt` scripts to the root of the SD card.

## Software Setup

Tested with:

| Component | Version |
|---|---|
| ESP32 board support (by Espressif Systems) | 3.3.6 |
| TFT_eSPI (LILYGO's copy and the standard library) | 2.5.43 |

### Step 1: Install Arduino IDE

Download and install the latest Arduino IDE from [arduino.cc](https://www.arduino.cc/en/software).

### Step 2: Install ESP32 Board Support

1. Open Arduino IDE
2. Go to **File > Preferences**
3. Add to **Additional Board Manager URLs**:
   ```
   https://raw.githubusercontent.com/espressif/arduino-esp32/gh-pages/package_esp32_index.json
   ```
4. Go to **Tools > Board > Boards Manager**
5. Search for "esp32", find **ESP32 by Espressif Systems**, select version **3.3.6** in the version dropdown and install it

Do not install or update to 4.0.0: it makes the sketch too big for the partition scheme used here (see [Sketch Too Big](#sketch-too-big)).

### Step 3: Install the Display Library (TFT_eSPI)

`TFT_eSPI` is the only library you need to install. Everything else (WiFi, WebServer, LittleFS, SD_MMC, USB HID, ...) is included with the ESP32 board support.

`TFT_eSPI` has to be configured for the display and pins of the T-Dongle-S3. Use **one** of the options below. The library goes into the `libraries` folder of your Arduino sketchbook, e.g. `Documents/Arduino/libraries/` (see **File > Preferences > Sketchbook location**).

#### Option A: Standard library (recommended)
1. Install **TFT_eSPI** (by Bodmer) via **Sketch > Include Library > Manage Libraries**. Tested with version 2.5.43.
2. Nothing to copy or edit: the library picks up [`User_Setup.h`](User_Setup.h) from the sketch folder.

If the display stays blank or the board keeps restarting (for example with an older ESP32 board support version), copy `User_Setup.h` to `libraries/TFT_eSPI/User_Setup.h`, replacing the existing file. Repeat this after every library update.

Do not use the library's own `Setup209_LilyGo_T_Dongle_S3.h` with version 2.5.43. It lacks `USE_HSPI_PORT`, which makes the board crash when the display starts.

#### Option B: LILYGO's copy (already configured)
1. Download the [LILYGO T-Dongle-S3 repository](https://github.com/Xinyuan-LilyGO/T-Dongle-S3) (**Code > Download ZIP**). Known working revision: [`6fecd40`](https://github.com/Xinyuan-LilyGO/T-Dongle-S3/tree/6fecd40f85932b16801742b4344a41e76c60a06b/lib).
2. Copy the `lib/TFT_eSPI` folder into your `libraries` folder, replacing any existing `TFT_eSPI`.
3. Do not edit it. The other libraries in `lib` are not needed.

### Step 4: Configure the Board

1. **Select Board:**
   - Go to **Tools > Board > esp32**
   - Select **ESP32S3 Dev Module**

2. **Configure USB Settings (CRITICAL FOR HID):**
   - **USB CDC On Boot**: **Enabled** ⚠️ REQUIRED
   - **Upload Mode**: **UART0 / Hardware CDC**
   - **USB Mode** (if visible): **Hardware CDC and JTAG**

3. **Other Settings:**
   - **PSRAM**: **Disabled** (not needed)
   - **Flash Size**: **4MB**
   - **Partition Scheme**: **Default 4MB with spiffs**
   - **CPU Frequency**: 240MHz

4. Select the correct **Port**

### Step 5: Upload Sketch and Web Files

1. Open `esp32-s3/esp32-s3.ino` and upload it: **Sketch > Upload**. If the board has no serial port, enter [bootloader mode](#re-uploading-sketches-bootloader-mode) first.
2. Upload the web files (see below)

## Uploading Web Interface Files (LittleFS or SD Card)

The web interface files (HTML, CSS, JS) and configuration files must be available for the device to function. You have two options:

### Option 1: Using an SD Card (Recommended for T-Dongle-S3)
If you are using a LILYGO T-Dongle-S3 with a microSD card, you can simply copy the contents of the `data` directory from this project to the root of your SD card. The device will automatically detect the SD card and serve the files from there, prioritizing it over internal storage.

### Option 2: Using LittleFS (Internal Flash)
If you don't use an SD card, the files must be uploaded to the ESP32-S3's internal LittleFS filesystem.

For detailed, step-by-step instructions on how to install the LittleFS upload plugin and upload your data, please refer to the **[LittleFS Setup Guide](../docs/LITTLEFS_SETUP.md)** in the main project directory.

## Re-uploading Sketches (Bootloader Mode)

**Important:** Once the sketch is running, the ESP32-S3 presents itself as a USB HID device (keyboard/mouse) instead of a serial port. To upload new code, you must enter bootloader mode.

### Method 1: Using BOOT + RESET Buttons
1. Hold the **BOOT** button
2. Press and release the **RESET** button (while still holding BOOT)
3. Release the **BOOT** button
4. The device should now appear as a serial port in Arduino IDE

### Method 2: Using BOOT Button Only (No RESET Button)
1. Unplug the device from USB
2. Hold the **BOOT** button
3. Plug the device back in (while holding BOOT)
4. Release the **BOOT** button after 1-2 seconds
5. The device should now appear as a serial port

### After Uploading
Press the **RESET** button (or unplug/replug) to exit bootloader mode and run your sketch.

## Troubleshooting Upload Issues

### "Resource busy" or "Could not open port" Error

This occurs when another process is using the serial port.

**Solutions:**
1. **Close the Serial Monitor** in Arduino IDE
2. **Close other serial applications** (terminal apps, other IDEs, etc.)
3. **Find and kill the blocking process:**
   ```bash
   lsof /dev/cu.usbmodem*
   kill -9 <PID>
   ```
4. **If still busy, restart:**
   - Unplug the device
   - Close Arduino IDE completely
   - Reopen Arduino IDE
   - Enter bootloader mode and plug in
   - Upload immediately

## Configuration

Project settings are located in the `config.h` file. You can adjust the following parameters there:

- **Display Rotation**: Change `DISPLAY_ROTATION` if the screen orientation is incorrect.
- **WiFi Credentials**: Default AP SSID and password.
- **Web Authentication**: Default login credentials for the web interface.
- **SD Card Pins**: Configuration for the microSD card slot (pre-configured for T-Dongle-S3).

Display pins and driver are **not** in `config.h`. They belong to the `TFT_eSPI` library (see [Step 3](#step-3-install-the-display-library-tft_espi)). For a board with a different pinout, use Option A and change the pins in `User_Setup.h`.

## Troubleshooting

### Sketch Too Big
If compiling fails with `text section exceeds available space in board`, check the installed ESP32 board support version in **Tools > Board > Boards Manager**. Version 4.0.0 produces a larger binary (102% of the available space, compared to 94% with 3.3.6). Install version **3.3.6**, then check the [board settings](#step-4-configure-the-board) again, as they may have been reset.

### Device Not Appearing in Arduino IDE
- The device is likely in HID mode. Enter bootloader mode (see "Re-uploading Sketches" above)
- On T-Dongle-S3, the BOOT button is typically on the side or bottom of the board

### Display Issues
- **Blank/garbled, or the board keeps restarting**: `TFT_eSPI` is probably not configured for this board. Redo [Step 3](#step-3-install-the-display-library-tft_espi)
- **Wrong orientation**: Adjust `DISPLAY_ROTATION` in `config.h`

### USB HID Not Working
- **Enable "USB CDC On Boot"** in Tools menu (most common issue)
- Reconnect USB cable after upload
- Check Serial Monitor for "USB HID initialized successfully"

See full README for complete troubleshooting guide.

## First Use

1. Device creates AP: `USB-HID-Setup` (password: `HID_M4ster`)
2. Connect and go to `http://192.168.4.1`
3. Login: `admin` / `WiFi_HID!826`
4. Configure your WiFi or use directly
5. Once connected to WiFi, the device also advertises itself via mDNS as `wifi-hid.local` (if your OS/network supports mDNS resolution)

## Support

For detailed documentation, troubleshooting, and support, see the main project repository.
