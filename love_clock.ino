#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include <WiFiManager.h>
#include <Preferences.h>

// one point of the heart's surface after turning it
struct SP { float xs, d, rx, ny, rz; };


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

LGFX_Sprite heart(&tft);   // off-screen canvas for the heart
LGFX_Sprite timeSpr(&tft);   // off-screen canvas for the time line
LGFX_Sprite lineSpr(&tft);   // ...for the date and counter lines

// draw one line of text off-screen, then copy it to the screen in one go
void drawLine(LGFX_Sprite& spr, int y, const char* text,
              const lgfx::IFont* font, uint16_t color, uint16_t bg) {
  spr.fillSprite(bg);
  spr.setFont(font);
  spr.setTextDatum(middle_center);
  spr.setTextColor(color);
  spr.drawString(text, 160, spr.height() / 2);
  spr.pushSprite(0, y);
}
const int HW = 120, HH = 108;       // heart size in pixels
const int HX = 100, HY = 12;        // its position on screen
uint8_t inMask[HH][HW];                     // 1 = pixel is inside the heart
uint8_t HQ[HH][HW];                         // thickness of the heart here (x10 pixels)
int8_t NX[HH][HW], NY[HH][HW], NZ[HH][HW];  // which way each point faces

int imin(int a, int b) { return a < b ? a : b; }

// runs ONCE in setup(): builds the 3D shape of the heart
void buildHeartMap() {
  uint16_t* D   = new uint16_t[HW * HH];   // distance to the edge
  uint16_t* tmp = new uint16_t[HW * HH];

  // 1) inside or outside?
  for (int j = 0; j < HH; j++)
    for (int i = 0; i < HW; i++) {
      float y = 1.3f - j * 2.45f / HH;
      float x = (i - HW / 2.0f) / (HW / 2.0f) * 1.3f;
      float a = x * x + y * y - 1.0f;
      bool in = (a * a * a - x * x * y * y * y) <= 0;
      inMask[j][i] = in;
      D[j * HW + i] = in ? 10000 : 0;
    }

  // 2) distance to the edge: one sweep forwards, one backwards
  for (int j = 0; j < HH; j++)
    for (int i = 0; i < HW; i++) {
      int k = j * HW + i;
      if (!D[k]) continue;
      int v = D[k];
      if (i > 0) v = imin(v, D[k - 1] + 3);
      if (j > 0) {
        v = imin(v, D[k - HW] + 3);
        if (i > 0)      v = imin(v, D[k - HW - 1] + 4);
        if (i < HW - 1) v = imin(v, D[k - HW + 1] + 4);
      }
      D[k] = v;
    }
  for (int j = HH - 1; j >= 0; j--)
    for (int i = HW - 1; i >= 0; i--) {
      int k = j * HW + i;
      if (!D[k]) continue;
      int v = D[k];
      if (i < HW - 1) v = imin(v, D[k + 1] + 3);
      if (j < HH - 1) {
        v = imin(v, D[k + HW] + 3);
        if (i < HW - 1) v = imin(v, D[k + HW + 1] + 4);
        if (i > 0)      v = imin(v, D[k + HW - 1] + 4);
      }
      D[k] = v;
    }

  // 3) smooth the distance (x16 so whole numbers keep precision)
  for (int k = 0; k < HW * HH; k++) D[k] *= 16;
  for (int pass = 0; pass < 6; pass++) {
    for (int j = 0; j < HH; j++)
      for (int i = 0; i < HW; i++) {
        uint32_t sum = 0;
        for (int dy = -1; dy <= 1; dy++)
          for (int dx = -1; dx <= 1; dx++) {
            int jj = j + dy, ii = i + dx;
            if (jj < 0) jj = 0; if (jj >= HH) jj = HH - 1;
            if (ii < 0) ii = 0; if (ii >= HW) ii = HW - 1;
            sum += D[jj * HW + ii];
          }
        tmp[j * HW + i] = (sum + 4) / 9;
      }
    uint16_t* sw = D; D = tmp; tmp = sw;      // swap the two buffers
  }
  for (int j = 0; j < HH; j++)
    for (int i = 0; i < HW; i++)
      if (!inMask[j][i]) D[j * HW + i] = 0;

  // 4) round "balloon" profile: thickness + which way each point faces
  float dmax = 1;
  for (int k = 0; k < HW * HH; k++) if (D[k] / 48.0f > dmax) dmax = D[k] / 48.0f;
  const float A = dmax * 0.9f, KZ = 0.55f;   // KZ = how thick the heart is
  for (int j = 0; j < HH; j++)
    for (int i = 0; i < HW; i++) {
      if (!inMask[j][i]) { HQ[j][i] = 0; NX[j][i] = 0; NY[j][i] = 0; NZ[j][i] = 127; continue; }
      float u = D[j * HW + i] / 48.0f / dmax;
      if (u > 1) u = 1;
      float q = 1.0f - (1.0f - u) * (1.0f - u);
      q = sqrtf(q < 1e-4f ? 1e-4f : q);
      HQ[j][i] = (uint8_t)(KZ * A * q * 10);
      float S = KZ * A * (1.0f - u) / (dmax * q);   // steepness: vertical at the rim
      if (S > 12) S = 12;
      int il = i > 0 ? i - 1 : i, ir = i < HW - 1 ? i + 1 : i;
      int ju = j > 0 ? j - 1 : j, jd = j < HH - 1 ? j + 1 : j;
      float gx = ((int)D[j * HW + ir] - (int)D[j * HW + il]) / 2.0f;  // direction into the heart
      float gy = ((int)D[jd * HW + i] - (int)D[ju * HW + i]) / 2.0f;
      float gl = sqrtf(gx * gx + gy * gy) + 1e-6f;
      float nx = -S * gx / gl, ny = S * gy / gl, nz = 1.0f;
      float len = sqrtf(nx * nx + ny * ny + nz * nz);
      NX[j][i] = (int8_t)(nx / len * 127);
      NY[j][i] = (int8_t)(ny / len * 127);
      NZ[j][i] = (int8_t)(nz / len * 127);
    }

  delete[] D; delete[] tmp;   // free the temporary memory
}


uint8_t topC[3], botC[3], bgC[3];   // current colours
int lastMinute = -1;

uint8_t mix(uint8_t a, uint8_t b, float t) { return a + (b - a) * t; }
uint8_t clamp8(float v) { return v < 0 ? 0 : (v > 255 ? 255 : (uint8_t)v); }

// colour wheel -> RGB.  h = angle 0..360, s = saturation 0..1, v = brightness 0..1
void hsvToRgb(float h, float s, float v, uint8_t out[3]) {
  h = fmodf(h, 360.0f);
  if (h < 0) h += 360.0f;
  float c = v * s;                                  // how much colour
  float x = c * (1 - fabsf(fmodf(h / 60.0f, 2) - 1));
  float m = v - c;                                  // how much grey/white
  float r, g, b;
  if      (h < 60)  { r = c; g = x; b = 0; }
  else if (h < 120) { r = x; g = c; b = 0; }
  else if (h < 180) { r = 0; g = c; b = x; }
  else if (h < 240) { r = 0; g = x; b = c; }
  else if (h < 300) { r = x; g = 0; b = c; }
  else              { r = c; g = 0; b = x; }
  out[0] = (r + m) * 255;
  out[1] = (g + m) * 255;
  out[2] = (b + m) * 255;
}

// pick today's colours from the time
void updatePalette(int minuteOfDay) {
  float p = ((minuteOfDay - 360 + 1440) % 1440) / 1440.0f;  // 0 at 6:00 ... 1 at next 6:00
  float tri = (p < 0.5f) ? p * 2 : (1 - p) * 2;             // 0 -> 1 (at 18:00) -> 0
  float hue = 250 + 90 * tri;                               // 250 blue-violet ... 340 magenta-red
  hsvToRgb(hue + 45, 0.60f, 1.00f, topC);   // light, pastel, shifted a bit
  hsvToRgb(hue,      1.00f, 0.55f, botC);   // deep, full colour
  hsvToRgb(hue,      0.60f, 0.09f, bgC);    // background: almost black, slight tint
}

float zb[HW], bx[HW], by[HW], bz[HW];   // per-row: nearest depth + its direction
float gSin, gCos, gBeat;

SP project(float x, float z, float nx, float ny, float nz) {
  SP p;
  p.xs = (x * gCos + z * gSin) * gBeat + HW / 2.0f;   // where it lands on screen
  p.d  = -x * gSin + z * gCos;                        // how close to us it is
  p.rx = nx * gCos + nz * gSin;                       // its direction, turned
  p.ny = ny;
  p.rz = -nx * gSin + nz * gCos;
  return p;
}

// draw a piece of surface between two points, keeping only what is nearest
void plotSeg(const SP& a, const SP& b) {
  float lo = a.xs < b.xs ? a.xs : b.xs, hi = a.xs < b.xs ? b.xs : a.xs;
  int p0 = (int)ceilf(lo - 0.5f), p1 = (int)floorf(hi + 0.5f);
  float span = b.xs - a.xs;
  for (int p = p0; p <= p1; p++) {
    if (p < 0 || p >= HW) continue;
    float t = fabsf(span) < 1e-6f ? 0 : (p - a.xs) / span;
    if (t < 0) t = 0; if (t > 1) t = 1;
    float d = a.d + (b.d - a.d) * t;
    if (d > zb[p]) {
      zb[p] = d;
      bx[p] = a.rx + (b.rx - a.rx) * t;
      by[p] = a.ny + (b.ny - a.ny) * t;
      bz[p] = a.rz + (b.rz - a.rz) * t;
    }
  }
}

// rim point: where front and back meet, facing outwards
SP rimPoint(float x, int j, int i) {
  float nx = NX[j][i], ny = NY[j][i];
  float l = sqrtf(nx * nx + ny * ny);
  if (l < 1) { nx = (x < 0) ? -1 : 1; ny = 0; l = 1; }
  return project(x, 0, nx / l, ny / l, 0);
}

void drawHeart(float angle, float beat) {
  gCos = cosf(angle); gSin = sinf(angle); gBeat = beat;
  const float Lx = -0.501f, Ly = 0.602f, Lz = 0.622f;  // light: top left, in front
  const float Hx = -0.278f, Hy = 0.334f, Hz = 0.901f;  // direction of the shine
  uint16_t bg = tft.color565(bgC[0], bgC[1], bgC[2]);

  for (int py = 0; py < HH; py++) {
    for (int p = 0; p < HW; p++) zb[p] = -1e9f;
    int oy = (int)(HH / 2.0f + (py - HH / 2.0f) / beat);
    if (oy >= 0 && oy < HH) {
      for (int side = 1; side >= -1; side -= 2) {      // front, then back
        bool open = false;
        SP prev;
        for (int i = 0; i <= HW; i++) {
          bool ins = i < HW && inMask[oy][i];
          if (ins && !open) { prev = rimPoint(i - 0.5f - HW / 2.0f, oy, i); open = true; }
          if (ins) {
            SP cur = project(i - HW / 2.0f, HQ[oy][i] / 10.0f * side,
                             NX[oy][i] / 127.0f, NY[oy][i] / 127.0f, NZ[oy][i] / 127.0f * side);
            plotSeg(prev, cur);
            prev = cur;
          } else if (open) {
            plotSeg(prev, rimPoint(i - 0.5f - HW / 2.0f, oy, i - 1));
            open = false;
          }
        }
      }
    }
    for (int px = 0; px < HW; px++) {
      if (zb[px] < -1e8f) { heart.drawPixel(px, py, bg); continue; }
      float nx = bx[px], ny = by[px], nz = bz[px];
      float len = sqrtf(nx * nx + ny * ny + nz * nz) + 1e-6f;
      nx /= len; ny /= len; nz /= len;
      float diff = nx * Lx + ny * Ly + nz * Lz;   // facing the light?
      if (diff < 0) diff = 0;
      float sp = nx * Hx + ny * Hy + nz * Hz;
      if (sp < 0) sp = 0;
      float s2 = sp * sp, s4 = s2 * s2, s8 = s4 * s4, s16 = s8 * s8;
      float shine = s16 * s16 * 0.8f;             // sp^32: glossy spot
      float t = (px / (float)(HW - 1) + py / (float)(HH - 1)) * 0.5f;
      float light = 0.15f + diff;
      heart.drawPixel(px, py, heart.color565(
        clamp8((topC[0] + (botC[0] - topC[0]) * t) * light + 255 * shine),
        clamp8((topC[1] + (botC[1] - topC[1]) * t) * light + 255 * shine),
        clamp8((topC[2] + (botC[2] - topC[2]) * t) * light + 255 * shine)));
    }
  }
  heart.pushSprite(HX, HY);
}

// time, date and counter: redrawn once a minute
void drawInfo(struct tm& now) {
  uint16_t bg    = tft.color565(bgC[0], bgC[1], bgC[2]);
  uint16_t textC = tft.color565(mix(topC[0],255,0.6), mix(topC[1],255,0.6), mix(topC[2],255,0.6));
  uint16_t accC  = tft.color565(topC[0], topC[1], topC[2]);

  
    // background only where there is no text (text lines paint their own)
  tft.fillRect(0, 0, 320, HY, bg);                    // above the heart
  tft.fillRect(0, HY, HX, HH, bg);                    // left of the heart
  tft.fillRect(HX + HW, HY, 320 - HX - HW, HH, bg);   // right of the heart
  tft.fillRect(0, 120, 320, 11, bg);                  // gaps between lines
  tft.fillRect(0, 169, 320, 10, bg);
  tft.fillRect(0, 201, 320, 1, bg);
  tft.fillRect(0, 224, 320, 16, bg);

  char timeStr[6], dateStr[20];
  strftime(timeStr, sizeof(timeStr), "%H:%M", &now);
  strftime(dateStr, sizeof(dateStr), "%a  %d.%m.%Y", &now);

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

  drawLine(timeSpr, 131, timeStr, &fonts::Orbitron_Light_32, textC, bg);
  drawLine(lineSpr, 179, dateStr, &fonts::FreeSans9pt7b,     textC, bg);
  drawLine(lineSpr, 202, daysStr, &fonts::FreeSans9pt7b,     accC,  bg);
}

void setup() {
  Serial.begin(115200);
  tft.init();
  tft.setRotation(1);
  tft.setBrightness(200);
  buildHeartMap();                 // build first, while memory is free
  heart.setColorDepth(16);
  heart.createSprite(HW, HH);
  timeSpr.setColorDepth(16);
  timeSpr.createSprite(320, 38);
  lineSpr.setColorDepth(16);
  lineSpr.createSprite(320, 22);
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
  struct tm now;
  if (!getLocalTime(&now, 0)) return;       // no time yet: try again

  int minuteOfDay = now.tm_hour * 60 + now.tm_min; 
  if (minuteOfDay != lastMinute) {          // runs once a minute
    lastMinute = minuteOfDay;
    updatePalette(minuteOfDay);
    bool night = now.tm_hour >= 22 || now.tm_hour < 6;
    tft.setBrightness(night ? 60 : 200);    // dimmer at night
    drawInfo(now);
  }

  float t = millis() / 1000.0f;
               // seconds since start
  drawHeart(t * 1.2f, 1.0f + 0.04f * sinf(t * 7.5f));  // spin + gentle beat
}