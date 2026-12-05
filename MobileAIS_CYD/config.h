// MobileAIS_CYD - configuration
// Board: ESP32-2432S028R "Cheap Yellow Display" (CYD)
#pragma once
#include <stdint.h>

#define FW_VERSION "MobileAIS-CYD 0.7.3"

// ---------------- Board variant / display panel ----------------
// The USB-port count does NOT reliably tell the panel type. Markus's two-USB
// (USB-C + micro-USB) unit was tested on 2026-11-27 with CYD_display_test:
// ILI9341, colors NOT inverted, backlight on IO21. Many other two-USB CYDs use
// an ST7789 that needs inverted colors; for those set CYD_PANEL_ST7789 1.
// Symptom of the wrong setting: inverted colors (red shows cyan, white shows black).
#ifndef CYD_TWO_USB
#define CYD_TWO_USB 1        // board has two USB ports (info only; panel chosen below)
#endif
#ifndef CYD_PANEL_ST7789
#define CYD_PANEL_ST7789 0   // 0 = ILI9341, not inverted (Markus's unit)
#endif
#define TFT_SPI_HZ 27000000  // the speed the display test ran at

// ---------------- AIS serial in (UART2) ----------------
// RS-232 -> MAX3232 TTL adapter (powered from 3.3 V) -> CN1 connector.
// CN1 pinout: GND, IO22, IO27, 3.3V
#define AIS_RX_PIN 27          // adapter TXD (TTL out) -> IO27
#define AIS_TX_PIN 22          // IO22 -> adapter RXD (optional, unused for logging)
// Alternative RX: IO35 on P3 (input only, fine for RX). Then set AIS_RX_PIN 35.
#define AIS_BAUD_DEFAULT 115200  // old ais_logger ran 115200. Change on Settings page.
#define AIS_RX_BUFFER 16384      // same as old logger: covers SD write stalls
static const uint32_t kBaudChoices[] = {4800, 9600, 38400, 57600, 115200};
static const int kBaudChoiceCount = sizeof(kBaudChoices) / sizeof(kBaudChoices[0]);

// ---------------- microSD (VSPI, separate from display) ----------------
#define SD_CS_PIN 5
#define SD_SCK_PIN 18
#define SD_MISO_PIN 19
#define SD_MOSI_PIN 23
#define SD_SPI_MHZ 16
#define LOG_BAD_CHECKSUM 0       // old logger dropped bad-checksum lines (counted only)
#define SYNC_EVERY_LINES 25      // old logger: flush every 25 lines or 5 s
#define SYNC_EVERY_MS 5000
#define STATUS_EVERY_MS 60000    // /status.txt rewrite, as before
#define SD_RETRY_MS 20000

// ---------------- Display / touch (fixed by the board) ----------------
#define TFT_SCLK 14
#define TFT_MOSI 13
#define TFT_MISO 12
#define TFT_DC 2
#define TFT_CS 15
#define TFT_BL 21
#define TOUCH_SCLK 25
#define TOUCH_MOSI 32
#define TOUCH_MISO 39
#define TOUCH_CS 33
#define TOUCH_IRQ 36

// ---------------- Other on-board parts ----------------
#define LED_R_PIN 4    // RGB LED, active LOW
#define LED_G_PIN 16
#define LED_B_PIN 17
#define SPEAKER_PIN 26 // through the on-board amp to the SPEAK connector
#define LDR_PIN 34
#define BOOT_BTN_PIN 0 // hold at power-up to recalibrate touch

// ---------------- Time ----------------
// Log files are named by local (Pacific) date, same as the old logger.
#define LOCAL_TZ "PST8PDT,M3.2.0,M11.1.0"
#define CLOCK_RESYNC_MS (10UL * 60UL * 1000UL)

// ---------------- Wi-Fi (touchscreen WIFI page + web page) ----------------
// Wi-Fi is OFF until you turn it on from the WIFI page; the choice is saved.
// Networks and passwords are entered on the screen or the web page and kept
// in NVS (Preferences). No passwords live in this source.
// With no known network in range it opens its own AP "MobileAIS-XXXX"; the
// AP password is random per board and shown on the WIFI page.
#define WIFI_TX_POWER WIFI_POWER_11dBm  // moderate: VHF radio and SD card are close by
#define TCP_PORT 23                     // NMEA TCP feed, same port as the old logger
