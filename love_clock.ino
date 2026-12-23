#include "secrets.h"
#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include <WiFiManager.h>
#include <Preferences.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include "font_uk.h"          // our font with Ukrainian letters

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
  lgfx::Touch_XPT2046 _touch;  // touchscreen chip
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
    { auto cfg = _touch.config();   // touchscreen: its own wires, its own SPI
      cfg.spi_host = SPI3_HOST;
      cfg.freq = 1000000;
      cfg.pin_sclk = 25;  cfg.pin_mosi = 32;
      cfg.pin_miso = 39;  cfg.pin_cs = 33;
      cfg.pin_int = 36;   cfg.bus_shared = false;
      _touch.config(cfg);
      _panel.setTouch(&_touch); }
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
LGFX_Sprite msgSpr(&tft);    // ...for message lines (Ukrainian font)

// draw one line of text off-screen, then copy it to the screen in one go
void drawLine(LGFX_Sprite& spr, int y, const char* text,
              const lgfx::IFont* font, uint16_t color, uint16_t bg) {
  spr.fillSprite(bg);
  if (font) spr.setFont(font);   // nullptr = keep the sprite's own font
  spr.setTextDatum(middle_center);
  spr.setTextColor(color);
  spr.drawString(text, spr.width() / 2, spr.height() / 2);
  spr.pushSprite(160 - spr.width() / 2, y);   // centred on the screen
}
const int HW = 120, HH = 108;       // heart size in pixels
int HX = 100;                       // heart x position (it slides in reading mode)
const int HY = 12;                  // heart y position
const int HX_CLOCK = 100, HX_READ = 192;   // where the heart sits on each screen
// The heart's shape. It is symmetrical, so only the LEFT half is stored (columns 0..HW/2).
// Each pixel is one 32-bit word: thickness | nx | ny. Whole words can live in IRAM, a part of
// the memory that normal byte data can't use, which leaves the normal memory for Telegram.
const int HALF = HW / 2 + 1;
volatile uint32_t* shape = nullptr;

// read one point of the heart; returns false if it is outside
inline bool shapeAt(int j, int i, float& thick, float& nx, float& ny) {
  bool mirror = i > HW / 2;
  int m = mirror ? HW - i : i;              // the right half is the left half, mirrored
  uint32_t w = shape[j * HALF + m];         // always a whole 32-bit read (IRAM needs that)
  if ((w & 0xFF) == 0) return false;
  thick = (w & 0xFF) / 10.0f;
  nx = (int8_t)((w >> 8) & 0xFF) / 127.0f;
  ny = (int8_t)((w >> 16) & 0xFF) / 127.0f;
  if (mirror) nx = -nx;
  return true;
}

int imin(int a, int b) { return a < b ? a : b; }

// runs ONCE in setup(): builds the 3D shape of the heart
void buildHeartMap() {
  uint8_t (*inMask)[HW] = (uint8_t (*)[HW]) malloc(HH * HW);  // 1 = inside; only needed while building
  shape = (uint32_t*) heap_caps_malloc(HH * HALF * 4, MALLOC_CAP_32BIT);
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
    for (int i = 0; i < HALF; i++) {
      if (!inMask[j][i]) { shape[j * HALF + i] = 0; continue; }
      float u = D[j * HW + i] / 48.0f / dmax;
      if (u > 1) u = 1;
      float q = 1.0f - (1.0f - u) * (1.0f - u);
      q = sqrtf(q < 1e-4f ? 1e-4f : q);
      uint32_t thick = (uint32_t)(KZ * A * q * 10);
      if (thick < 1) thick = 1;                     // 0 means "outside the heart"
      if (thick > 255) thick = 255;
      float S = KZ * A * (1.0f - u) / (dmax * q);   // steepness: vertical at the rim
      if (S > 12) S = 12;
      int il = i > 0 ? i - 1 : i, ir = i < HW - 1 ? i + 1 : i;
      int ju = j > 0 ? j - 1 : j, jd = j < HH - 1 ? j + 1 : j;
      float gx = ((int)D[j * HW + ir] - (int)D[j * HW + il]) / 2.0f;  // direction into the heart
      float gy = ((int)D[jd * HW + i] - (int)D[ju * HW + i]) / 2.0f;
      float gl = sqrtf(gx * gx + gy * gy) + 1e-6f;
      float nx = -S * gx / gl, ny = S * gy / gl, nz = 1.0f;
      float len = sqrtf(nx * nx + ny * ny + nz * nz);
      uint32_t bx8 = (uint8_t)(int8_t)(nx / len * 127);
      uint32_t by8 = (uint8_t)(int8_t)(ny / len * 127);
      shape[j * HALF + i] = thick | (bx8 << 8) | (by8 << 16);
    }

  delete[] D; delete[] tmp; free(inMask);   // free the temporary memory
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
  float thick, nx = 0, ny = 0;
  shapeAt(j, i, thick, nx, ny);
  float l = sqrtf(nx * nx + ny * ny);
  if (l < 0.01f) { nx = (x < 0) ? -1 : 1; ny = 0; l = 1; }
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
          float thick = 0, nx = 0, ny = 0;
          bool ins = i < HW && shapeAt(oy, i, thick, nx, ny);
          if (ins && !open) { prev = rimPoint(i - 0.5f - HW / 2.0f, oy, i); open = true; }
          if (ins) {
            float nz2 = 1.0f - nx * nx - ny * ny;          // direction has length 1, so z follows
            float nz = nz2 > 0 ? sqrtf(nz2) : 0;
            SP cur = project(i - HW / 2.0f, thick * side, nx, ny, nz * side);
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

// ---------- Telegram: the bot "Eros" ----------
WiFiClientSecure tgClient;        // encrypted connection
HTTPClient tgHttp;                // speaks HTTP over it, and keeps it open between requests

char msgBuf[400];                 // last message from Ihor (UTF-8 text)
volatile bool newMsg = false;     // Telegram task -> loop: "a message arrived"
volatile bool sendHeart = false;  // loop -> Telegram task: "she tapped"
volatile bool readNotify = false; // loop -> Telegram task: "she opened the message"
bool unread = false;              // a message is waiting: the tab is visible
bool reading = false;             // the reading screen is open
uint32_t readOpenedAt = 0;        // when she opened it (auto-close after 3 min)

// keep only what our font can show: coloured hearts become ❤, other emoji are removed
void cleanText(char* s) {
  uint8_t* r = (uint8_t*)s;
  uint8_t* w = (uint8_t*)s;
  while (*r) {
    int len = *r < 0x80 ? 1 : (*r >> 5) == 6 ? 2 : (*r >> 4) == 14 ? 3 : 4;   // bytes in this character
    for (int k = 1; k < len; k++) if (!r[k]) { *w = 0; return; }              // cut in half: drop it
    if (len == 4) {
      if (r[1] == 0x9F && r[2] == 0x92 && r[3] >= 0x93 && r[3] <= 0x9F) { *w++ = 0xE2; *w++ = 0x9D; *w++ = 0xA4; }
    } else if (len == 3 && r[0] == 0xEF && r[1] == 0xB8 && r[2] == 0x8F) {
      // invisible "emoji style" mark after a heart: skip
    } else if (*r == '\n' || *r == '\r' || *r == '\t') {
      *w++ = ' ';
    } else {
      for (int k = 0; k < len; k++) *w++ = r[k];
    }
    r += len;
  }
  *w = 0;
}

// one request to Telegram. body empty = GET, otherwise POST. Returns the HTTP code (200 = fine)
int tgRequest(const char* method, const String& body, String& answer) {
  String url = String("https://api.telegram.org/bot") + BOT_TOKEN + "/" + method;   // never print this!
  if (!tgHttp.begin(tgClient, url)) return -1;
  tgHttp.addHeader("Content-Type", "application/json");
  int code = body.length() ? tgHttp.POST(body) : tgHttp.GET();
  answer = code > 0 ? tgHttp.getString() : String();
  tgHttp.end();                                  // the connection itself stays open
  if (code < 0) tgClient.stop();                 // broken connection: start fresh next time
  static int lastCode = 0;
  if (code != lastCode) {                        // report only when something changes
    lastCode = code;
    Serial.printf("telegram: %d %s\n", code, code == 200 ? "OK"
                  : code == 401 || code == 404 ? "- WRONG TOKEN" : code < 0 ? "- no connection" : "- error");
  }
  return code;
}

bool tgSend(const char* text) {
  JsonDocument doc;
  doc["chat_id"] = MY_CHAT_ID;
  doc["text"] = text;
  String body, answer;
  serializeJson(doc, body);
  return tgRequest("sendMessage", body, answer) == 200;
}

void tgCheckMessages() {
  static int64_t offset = 0;                     // number of the next message we want
  JsonDocument ask;
  ask["offset"] = offset;
  ask["limit"] = 1;
  ask["allowed_updates"][0] = "message";
  String body, answer;
  serializeJson(ask, body);
  if (tgRequest("getUpdates", body, answer) != 200) return;

  JsonDocument doc;
  if (deserializeJson(doc, answer)) return;
  for (JsonObject u : doc["result"].as<JsonArray>()) {
    offset = u["update_id"].as<int64_t>() + 1;
    JsonObject m = u["message"];
    bool mine = m["chat"]["id"].as<int64_t>() == atoll(MY_CHAT_ID);
    const char* text = m["text"] | "";
    Serial.printf("message received, from Ihor: %s\n", mine ? "yes" : "NO");
    if (!mine || !*text || !strcmp(text, "/start")) continue;   // only Ihor can write
    strncpy(msgBuf, text, sizeof(msgBuf) - 1);
    msgBuf[sizeof(msgBuf) - 1] = 0;
    cleanText(msgBuf);
    newMsg = true;
    tgSend("💌 Доставлено на годинник");
  }
}

// runs on the OTHER processor core, so slow internet calls never freeze the heart
void telegramTask(void*) {
  tgClient.useBuiltinCACertBundle();   // only talk to the real Telegram (same trusted list as browsers)
  tgHttp.setReuse(true);               // one connection for everything
  tgHttp.setTimeout(8000);
  uint32_t lastReport = 0;
  for (;;) {
    if (WiFi.status() == WL_CONNECTED) {
      if (readNotify && tgSend("👀 Аліска прочитала твоє повідомлення")) readNotify = false;
      if (sendHeart && tgSend("Аліска думає про тебе ❤️")) sendHeart = false;
      tgCheckMessages();
    }
    if (millis() - lastReport > 60000) {   // once a minute: how is the memory doing?
      lastReport = millis();
      uint32_t freeMem = heap_caps_get_free_size(MALLOC_CAP_8BIT);
      Serial.printf("free memory %u, biggest block %u\n", (unsigned)freeMem,
                    (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
      if (freeMem < 20000) ESP.restart();  // safety net: a fresh start beats a frozen clock
    }
    vTaskDelay(pdMS_TO_TICKS(2000));       // ask Telegram every 2 seconds
  }
}

// remove the last character of a UTF-8 string (Ukrainian letters take 2 bytes)
void popChar(String& s) {
  while (s.length()) {
    uint8_t c = s[s.length() - 1];
    s.remove(s.length() - 1);
    if ((c & 0xC0) != 0x80) break;   // stop after the first byte of the character
  }
}

// make a line fit the screen, adding "…" if it had to be cut
void fitLine(String& s) {
  if (msgSpr.textWidth(s.c_str()) <= 304) return;
  while (s.length() && msgSpr.textWidth((s + "…").c_str()) > 304) popChar(s);
  s += "…";
}

// split a message into up to maxLines lines, word by word; returns how many lines
int wrapLines(const String& text, String* lines, int maxLines) {
  for (int k = 0; k < maxLines; k++) lines[k] = "";
  int cur = 0, pos = 0, len = text.length();
  bool cut = false;
  while (pos < len) {
    int sp = text.indexOf(' ', pos);
    if (sp < 0) sp = len;
    String word = text.substring(pos, sp);
    String test = lines[cur].length() ? lines[cur] + " " + word : word;
    if (lines[cur].length() == 0 || msgSpr.textWidth(test.c_str()) <= 304) lines[cur] = test;
    else if (cur + 1 < maxLines) lines[++cur] = word;
    else { cut = true; break; }             // no room left
    pos = sp + 1;
  }
  for (int k = 0; k <= cur; k++) fitLine(lines[k]);   // a very long word
  if (cut) {
    String& last = lines[cur];
    while (last.length() && msgSpr.textWidth((last + "…").c_str()) > 304) popChar(last);
    last += "…";
  }
  return cur + 1;
}

// the sideways "☆ New message" tab on the right edge
void drawTab(uint16_t color, uint16_t bg) {
  msgSpr.fillSprite(bg);
  msgSpr.setTextDatum(middle_center);
  msgSpr.setTextColor(color);
  msgSpr.drawString("☆ New message", msgSpr.width() / 2, msgSpr.height() / 2);
  msgSpr.pushRotateZoom(304, 120, 270, 1, 1);   // turned 90° so it reads bottom-to-top
}

// reading screen: small time top-left, heart top-right, message below
void drawReadScreen(const char* timeStr, uint16_t textC, uint16_t accC, uint16_t bg) {
  tft.fillRect(0, 0, 320, HY, bg);                      // above everything
  tft.fillRect(0, 50, 180, 120 - 50, bg);               // under the corner time
  tft.fillRect(180, HY, HX - 180, HH, bg);              // between corner and heart
  tft.fillRect(HX + HW, HY, 320 - HX - HW, HH, bg);     // right of the heart
  tft.fillRect(0, 120, 320, 4, bg);                     // above the message
  tft.fillRect(0, 234, 320, 6, bg);                     // below the message

  timeSpr.fillSprite(bg);
  timeSpr.setFont(&fonts::Orbitron_Light_24);
  timeSpr.setTextDatum(middle_left);
  timeSpr.setTextColor(textC);
  timeSpr.drawString(timeStr, 12, timeSpr.height() / 2);
  timeSpr.pushSprite(0, 12);

  String lines[5];
  int n = wrapLines(String(msgBuf), lines, 5);
  int first = (5 - n) / 2;                              // centre the block vertically
  for (int r = 0; r < 5; r++) {
    int k = r - first;
    const char* txt = (k >= 0 && k < n) ? lines[k].c_str() : "";
    drawLine(msgSpr, 124 + r * 22, txt, nullptr, r == first ? accC : textC, bg);
  }
}

// time, date and counter: redrawn once a minute
void drawInfo(struct tm& now) {
  uint16_t bg    = tft.color565(bgC[0], bgC[1], bgC[2]);
  uint16_t textC = tft.color565(mix(topC[0],255,0.6), mix(topC[1],255,0.6), mix(topC[2],255,0.6));
  uint16_t accC  = tft.color565(topC[0], topC[1], topC[2]);

  char timeStr[6], dateStr[20];
  strftime(timeStr, sizeof(timeStr), "%H:%M", &now);
  strftime(dateStr, sizeof(dateStr), "%a  %d.%m.%Y", &now);
  if (reading) {                            // message screen instead of the normal one
    drawReadScreen(timeStr, textC, accC, bg);
    return;
  }

  // background only where there is no text (text lines paint their own)
  tft.fillRect(0, 0, 320, HY, bg);                    // above the heart
  tft.fillRect(0, HY, HX, HH, bg);                    // left of the heart
  tft.fillRect(HX + HW, HY, 320 - HX - HW, HH, bg);   // right of the heart
  tft.fillRect(0, 120, 320, 11, bg);                  // gaps between lines
  tft.fillRect(0, 131, 70, 38, bg);                   // beside the (narrower) time
  tft.fillRect(250, 131, 70, 38, bg);
  tft.fillRect(0, 169, 320, 10, bg);
  tft.fillRect(0, 201, 320, 1, bg);
  tft.fillRect(0, 224, 320, 16, bg);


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
  drawLine(msgSpr, 179, dateStr, nullptr, textC, bg);   // same sprite + font as messages
  drawLine(msgSpr, 202, daysStr, nullptr, accC,  bg);
  if (unread) drawTab(accC, bg);            // "☆ New message" on the right
}

// Connect to Wi-Fi. We keep our OWN copy of the name and password, so a power cut never erases them.
void connectWifi() {
  String ssid = prefs.getString("ssid", "");
  String pass = prefs.getString("pass", "");
  bool ok = false;

  if (ssid.length()) {                         // we know a network: keep trying for up to 10 minutes
    showMsg("Connecting to Wi-Fi...", "Hold screen for setup");
    WiFi.mode(WIFI_STA);
    uint32_t started = millis(), lastTry = 0, heldSince = 0;
    while (millis() - started < 600000) {
      if (WiFi.status() == WL_CONNECTED) { ok = true; break; }
      if (lastTry == 0 || millis() - lastTry > 15000) {   // a router needs 1-3 min after a power cut
        lastTry = millis();
        WiFi.disconnect();
        WiFi.begin(ssid.c_str(), pass.c_str());
      }
      int32_t x, y;
      if (tft.getTouch(&x, &y)) {              // finger held for 1.5 s: open the setup page
        if (!heldSince) heldSince = millis();
        if (millis() - heldSince > 1500) break;
      } else heldSince = 0;
      delay(50);
    }
  }

  if (!ok) {                                   // first start, a new home, or she asked for it
    WiFi.disconnect();
    wm.setConfigPortalTimeout(180);            // nobody used the page for 3 min: restart and try again
    ok = ssid.length() ? wm.startConfigPortal("LoveClock-Setup") : wm.autoConnect("LoveClock-Setup");
    if (!ok) ESP.restart();
    prefs.putString("ssid", WiFi.SSID());      // remember the new network
    prefs.putString("pass", WiFi.psk());
  }
}

void setup() {
  Serial.begin(115200);
  tft.init();
  tft.setRotation(1);
  tft.setBrightness(200);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);

  prefs.begin("clock", false);                 // open storage "clock"
  tzChoice = prefs.getString("tz", "kyiv");    // default: Kyiv
  unread = prefs.getBool("unread", false);     // was a message waiting before the power went out?
  strncpy(msgBuf, prefs.getString("msg", "").c_str(), sizeof(msgBuf) - 1);

  wm.addParameter(&tzParam);
  wm.setAPCallback(onPortalStart);
  wm.setSaveParamsCallback(onSaveParams);

  connectWifi();                               // Wi-Fi FIRST: it needs a lot of memory
  const char* tz = (tzChoice == "warsaw") ? TZ_WARSAW : TZ_KYIV;
  configTzTime(tz, "pool.ntp.org", "time.google.com");

  // then the heart and the sprites, from the memory that is left
  buildHeartMap();
  heart.setColorDepth(16);
  heart.createSprite(HW, HH);
  timeSpr.setColorDepth(16);
  timeSpr.createSprite(180, 38);
  msgSpr.setColorDepth(16);
  msgSpr.createSprite(320, 22);
  msgSpr.loadFont(font_uk);                    // our Ukrainian font
  Serial.printf("usable memory: %u, biggest block %u (heart shape at %p)\n",
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT), (void*)shape);

  // Telegram runs in the background on core 0 (the heart runs on core 1)
  xTaskCreatePinnedToCore(telegramTask, "telegram", 12288, nullptr, 1, nullptr, 0);
  tft.fillScreen(TFT_BLACK);
}

void loop() {
  struct tm now;
  if (!getLocalTime(&now, 0)) return;       // no time yet: try again

  if (newMsg) {                             // Eros brought a message
    newMsg = false;
    if (!reading) unread = true;            // show the "New message" tab
    prefs.putString("msg", msgBuf);         // remember it in case the power goes out
    prefs.putBool("unread", unread);
    lastMinute = -1;                        // force a redraw right now
  }

  // ----- taps -----
  static uint32_t lastTap = 0;
  int32_t tx, ty;
  if (tft.getTouch(&tx, &ty) && millis() - lastTap > 800) {   // at most one tap per 0.8 s
    lastTap = millis();
    Serial.printf("tap at x=%d y=%d\n", (int)tx, (int)ty);    // for checking the touch zones
    if (reading) {
      reading = false;                      // any tap closes the message
    } else if (unread && tx > 250) {
      reading = true;                       // tap on the tab: open the message
      unread = false;
      prefs.putBool("unread", false);
      readOpenedAt = millis();
      readNotify = true;                    // tell Ihor she has read it
    } else {
      sendHeart = true;                     // any other tap: "Aliska is thinking of you"
    }
  }
  if (reading && millis() - readOpenedAt > 180000) reading = false;   // auto-close after 3 min

  // ----- heart slides between the two screens -----
  int target = reading ? HX_READ : HX_CLOCK;
  if (HX != target) {
    int step = (target > HX) ? 8 : -8;
    if (abs(target - HX) < 8) step = target - HX;
    uint16_t bg = tft.color565(bgC[0], bgC[1], bgC[2]);
    if (step > 0) tft.fillRect(HX, HY, step, HH, bg);              // strip it leaves on the left
    else          tft.fillRect(HX + HW + step, HY, -step, HH, bg); // ...or on the right
    HX += step;
    if (HX == target) lastMinute = -1;      // arrived: draw the new screen
  }

  int minuteOfDay = now.tm_hour * 60 + now.tm_min;
  if (minuteOfDay != lastMinute) {          // once a minute, or when something changed
    lastMinute = minuteOfDay;
    updatePalette(minuteOfDay);
    bool night = now.tm_hour >= 22 || now.tm_hour < 6;
    tft.setBrightness(night ? 60 : 200);    // dimmer at night
    drawInfo(now);
  }

  float t = millis() / 1000.0f;             // seconds since start
  bool excited = unread || (lastTap && millis() - lastTap < 1500);
  float beatSpeed = excited ? 14.0f : 7.5f; // faster heartbeat while a message waits / after a tap
  float beatSize  = excited ? 0.08f : 0.04f;
  drawHeart(t * 1.2f, 1.0f + beatSize * sinf(t * beatSpeed));  // spin + beat
}
