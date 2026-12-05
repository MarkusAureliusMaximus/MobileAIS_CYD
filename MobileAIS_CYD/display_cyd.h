// LovyanGFX setup for the CYD. Nothing to edit inside the library
// (unlike TFT_eSPI's User_Setup.h). Board variant is chosen in config.h.
#pragma once
#ifdef MOBILEAIS_HOST_MOCK
#include "host_display.h"   // box-only screenshot harness (host_tests/), not used on the board
#else
#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include "config.h"

class LGFX_CYD : public lgfx::LGFX_Device {
#if CYD_PANEL_ST7789
  lgfx::Panel_ST7789 _panel;
#else
  lgfx::Panel_ILI9341 _panel;
#endif
  lgfx::Bus_SPI _bus;
  lgfx::Touch_XPT2046 _touch;

 public:
  LGFX_CYD() {
    {
      auto cfg = _bus.config();
      cfg.spi_host = HSPI_HOST;  // display on HSPI; SD card has VSPI to itself
      cfg.spi_mode = 0;
      cfg.freq_write = TFT_SPI_HZ;
      cfg.freq_read = 8000000;
      cfg.spi_3wire = false;
      cfg.use_lock = true;
      cfg.dma_channel = SPI_DMA_CH_AUTO;
      cfg.pin_sclk = TFT_SCLK;
      cfg.pin_mosi = TFT_MOSI;
      cfg.pin_miso = TFT_MISO;
      cfg.pin_dc = TFT_DC;
      _bus.config(cfg);
      _panel.setBus(&_bus);
    }
    {
      auto cfg = _panel.config();
      cfg.pin_cs = TFT_CS;
      cfg.pin_rst = -1;
      cfg.pin_busy = -1;
      cfg.panel_width = 240;
      cfg.panel_height = 320;
      cfg.offset_rotation = 0;
      cfg.readable = true;
#if CYD_PANEL_ST7789
      cfg.invert = true;   // ST7789 CYD panels need inverted colors
#else
      cfg.invert = false;
#endif
      cfg.rgb_order = false;
      cfg.dlen_16bit = false;
      cfg.bus_shared = false;
      _panel.config(cfg);
    }
    // Backlight (IO21) is driven by ui.cpp (backlightBegin/backlightSet), not by LovyanGFX:
    // it goes HIGH before the panel init, then dims with the core-3.x LEDC API, and falls
    // back to plain on/off if LEDC can't attach.
    {
      auto cfg = _touch.config();
      cfg.x_min = 200;  cfg.x_max = 3900;   // rough defaults; real values come
      cfg.y_min = 200;  cfg.y_max = 3900;   // from the on-screen calibration
      cfg.pin_int = TOUCH_IRQ;
      cfg.bus_shared = false;
      cfg.offset_rotation = 0;
      cfg.spi_host = -1;   // touch has its own pins: software SPI
      cfg.freq = 1000000;
      cfg.pin_sclk = TOUCH_SCLK;
      cfg.pin_mosi = TOUCH_MOSI;
      cfg.pin_miso = TOUCH_MISO;
      cfg.pin_cs = TOUCH_CS;
      _touch.config(cfg);
      _panel.setTouch(&_touch);
    }
    setPanel(&_panel);
  }
};
#endif  // MOBILEAIS_HOST_MOCK
