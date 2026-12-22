#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include <WiFi.h>
#include <time.h>
#include "secrets.h"

// Kyiv time with automatic summer/winter switch
const char* TZ_KYIV = "EET-2EEST,M3.5.0/3,M10.5.0/4";

// Describes OUR board to the library: which chip, which pins
class LGFX : public lgfx::LGFX_Device {
  lgfx::Panel_ST7789 _panel;   // screen chip
  lgfx::Bus_SPI _bus;          // wires the ESP32 uses to talk to it
  lgfx::Light_PWM _light;      // backlight
public:
  LGFX() {
    { auto cfg = _bus.config();
      cfg.spi_host = SPI2_HOST;
      cfg.freq_write = 40000000;
      cfg.pin_sclk = 14;  cfg.pin_mosi = 13;
      cfg.pin_miso = 12;  cfg.pin_dc = 2;
      _bus.config(cfg);
      _panel.setBus(&_bus); }
    { auto cfg = _panel.config();
      cfg.pin_cs = 15;  cfg.pin_rst = -1;
      cfg.panel_width = 240;  cfg.panel_height = 320;
      cfg.invert = false;     // may need to flip
      cfg.rgb_order = false;  // may need to flip
      _panel.config(cfg); }
    { auto cfg = _light.config();
      cfg.pin_bl = 21;  cfg.pwm_channel = 7;
      _light.config(cfg);
      _panel.setLight(&_light); }
    setPanel(&_panel);
  }
};

LGFX tft;  // our screen object

void setup() {
  tft.init();
  tft.setRotation(1);
  tft.setBrightness(200);
  tft.fillScreen(TFT_BLACK);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);
  tft.setTextSize(2);
  tft.setCursor(10, 10);
  tft.print("Connecting to Wi-Fi...");

  WiFi.begin(WIFI_SSID, WIFI_PASS);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);                       // wait until connected
  }

  // ask internet time servers for the exact time
  configTzTime(TZ_KYIV, "pool.ntp.org", "time.google.com");
  tft.fillScreen(TFT_BLACK);
}

void loop() {
  struct tm now;                      // holds hours, minutes, day...
  if (getLocalTime(&now)) {
    char timeStr[9], dateStr[11];
    strftime(timeStr, sizeof(timeStr), "%H:%M:%S", &now);
    strftime(dateStr, sizeof(dateStr), "%d.%m.%Y", &now);

    tft.setTextDatum(middle_center);  // centre text on x,y
    tft.setTextSize(5);
    tft.drawString(timeStr, 160, 100);
    tft.setTextSize(2);
    tft.drawString(dateStr, 160, 160);
  }
  delay(1000);                        // update once per second
}