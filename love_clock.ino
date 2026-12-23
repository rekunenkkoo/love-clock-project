#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include <WiFiManager.h>
#include <Preferences.h>


// Kyiv time with automatic summer/winter switch
const char* TZ_KYIV   = "EET-2EEST,M3.5.0/3,M10.5.0/4";
const char* TZ_WARSAW = "CET-1CEST,M3.5.0,M10.5.0/3";

Preferences prefs;      // permanent storage (survives power cuts)
WiFiManager wm;         // the setup portal
String tzChoice;        // "kyiv" or "warsaw"

const char tzHtml[] =
  "<p><b>Timezone:</b></p>"
  "<input type='radio' name='tz' value='kyiv' checked> Kyiv<br>"
  "<input type='radio' name='tz' value='warsaw'> Warsaw";
WiFiManagerParameter tzParam(tzHtml);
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

void showMsg(const char* line1, const char* line2) {
  tft.fillScreen(TFT_BLACK);
  tft.setTextDatum(middle_center);
  tft.setTextSize(2);
  tft.drawString(line1, 160, 100);
  tft.drawString(line2, 160, 130);
}

// runs when the portal starts: tell her what to do
void onPortalStart(WiFiManager* m) {
  showMsg("Connect your phone to", "LoveClock-Setup Wi-Fi");
}

// runs when she presses Save on the page
void onSaveParams() {
  tzChoice = wm.server->arg("tz");
  prefs.putString("tz", tzChoice);
}

void setup() {
  Serial.begin(115200);
  tft.init();
  tft.setRotation(1);
  tft.setBrightness(200);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);

  prefs.begin("clock", false);                 // open storage "clock"
  tzChoice = prefs.getString("tz", "kyiv");    // default: Kyiv

  wm.addParameter(&tzParam);
  wm.setAPCallback(onPortalStart);
  wm.setSaveParamsCallback(onSaveParams);

  showMsg("Connecting to Wi-Fi...", "");
  
  if (!wm.autoConnect("LoveClock-Setup")) {
    ESP.restart();                             // something failed: try again
  }

  const char* tz = (tzChoice == "warsaw") ? TZ_WARSAW : TZ_KYIV;
  configTzTime(tz, "pool.ntp.org", "time.google.com");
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
    time_t nowSec = time(nullptr);
    struct tm start = { };
    start.tm_year = 126;
    start.tm_mon = 7;
    start.tm_mday = 22;
    start.tm_isdst = -1;
    long ddate  = mktime(&start);
    long passedDays = (nowSec - ddate) / 3600 / 24;
    char daysStr[30];
    snprintf(daysStr, sizeof(daysStr), "%ld Days together", passedDays);

    tft.drawString(daysStr, 160, 200);
  }
  delay(1000);                        // update once per second
}