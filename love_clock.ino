#include "secrets.h"
#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include <WiFiManager.h>
#include <Preferences.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include "font_uk.h"          // our font with Ukrainian letters
#include "heart_frames.h"     // 96 ready pictures of the turning heart

// Kyiv time with automatic summer/winter switch
const char* TZ_KYIV   = "EET-2EEST,M3.5.0/3,M10.5.0/4";
const char* TZ_WARSAW = "CET-1CEST,M3.5.0,M10.5.0/3";

Preferences prefs;      // permanent storage (survives power cuts)
WiFiManager wm;         // the setup portal
String tzChoice;        // "auto", "kyiv" or "warsaw"

const char tzHtml[] =
  "<p><b>Time zone:</b></p>"
  "<input type='radio' name='tz' value='auto' checked> Automatic<br>"
  "<input type='radio' name='tz' value='kyiv'> Kyiv<br>"
  "<input type='radio' name='tz' value='warsaw'> Warsaw";
WiFiManagerParameter tzParam(tzHtml);

// found by the internet task, applied by loop()
char tzFound[48];                 // time zone rule for the place where the Wi-Fi is
volatile long tzOffset = 0;       // seconds ahead of UTC there right now
volatile bool tzChanged = false;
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
  prefs.putString("tzmode", tzChoice);
}

LGFX_Sprite heart(&tft);    // off-screen canvas for the heart
LGFX_Sprite strip(&tft);    // 1/6 of the screen: everything is drawn here first, so nothing flickers
const int STRIP_H = 40;
lgfx::PointerWrapper ukData;
lgfx::VLWfont ukFont;        // our font with Ukrainian letters
const int HW = 120, HH = 108;       // heart size in pixels
uint8_t topC[3], botC[3], bgC[3], cardC[3], btnC[3];   // current colours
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
  float hue = 120 + 360 * p;   // one full circle a day: green 4:00, blue 12:00, red 20:00                               // 250 blue-violet ... 340 magenta-red
  hsvToRgb(hue + 45, 0.60f, 1.00f, topC);   // light, pastel, shifted a bit
  hsvToRgb(hue,      1.00f, 0.55f, botC);   // deep, full colour
  hsvToRgb(hue + 20, 0.80f, 0.12f, bgC);    // background: dark tint (this screen makes dark colours bluer)
  hsvToRgb(hue,      0.75f, 0.36f, cardC);  // message card
  hsvToRgb(hue,      0.70f, 0.70f, btnC);   // button
}

// ---------- the heart ----------
// It works like a flipbook: tools/make_heart.cpp calculated 96 pictures of the turning heart
// on a PC, and the clock only colours them. A pixel holds: light (7 bits), shine (5), alpha (4).
// alpha = how much of the pixel is covered by the heart. That is what makes the edges smooth.

// turn one stored pixel into a colour. t = 0..256, where we are on the diagonal gradient
inline void shadePixel(uint16_t p, int t, int out[3]) {
  int light = p >> 9, shine = (p >> 4) & 31;      // light 110 = normal
  shine = shine * shine / 5;
  for (int c = 0; c < 3; c++) {
    int v = (topC[c] * (256 - t) + botC[c] * t) * light / (256 * 110) + shine;
    out[c] = v > 255 ? 255 : v;
  }
}

// draw picture number "frame" into the heart sprite. size 1 = full size, 0.36 = small
void drawHeart(int frame, float size) {
  uint16_t* buf = (uint16_t*)heart.getBuffer();
  if (!buf) return;
  uint16_t bg = __builtin_bswap16(tft.color565(bgC[0], bgC[1], bgC[2]));   // sprites store colours byte-swapped

  const uint16_t* row[HH];                       // where each row of this picture starts
  const uint16_t* d = heartData + heartStart[frame];
  for (int j = 0; j < HH; j++) { row[j] = d; d += 1 + (*d >> 8); }

  // 5 and 6 bits per colour are not many, so smooth shades would turn into stripes.
  // Adding a tiny fixed pattern before rounding hides them ("dithering").
  static const uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
  int n = size > 0.99f ? 1 : (size > 0.6f ? 2 : 3);   // smaller heart: average n x n points
  int step = 65536 / (size * n), half = step / 2;

  for (int py = 0; py < HH; py++) {
    for (int px = 0; px < HW; px++) {
      int r = 0, g = 0, b = 0, cover = 0, c[3];
      for (int sy = 0; sy < n; sy++) {
        int y = n == 1 ? py : HH / 2 + (((py - HH / 2) * n + sy) * step + half >> 16);
        if (y < 0 || y >= HH) continue;
        const uint16_t* q = row[y];
        int first = *q & 0xFF, len = *q >> 8;
        for (int sx = 0; sx < n; sx++) {
          int x = n == 1 ? px : HW / 2 + (((px - HW / 2) * n + sx) * step + half >> 16);
          if (x < first || x >= first + len) continue;
          uint16_t p = q[1 + x - first];
          int al = p & 15;
          if (!al) continue;
          shadePixel(p, (x * 128) / HW + (y * 128) / HH, c);
          r += c[0] * al; g += c[1] * al; b += c[2] * al; cover += al;
        }
      }
      if (!cover) { buf[py * HW + px] = bg; continue; }
      int full = 15 * n * n, rest = full - cover;     // mix with the background at the edge
      int k = BAYER[py & 3][px & 3];
      r = (r + bgC[0] * rest) / full + k / 2;
      g = (g + bgC[1] * rest) / full + k / 4;
      b = (b + bgC[2] * rest) / full + k / 2;
      if (r > 255) r = 255; if (g > 255) g = 255; if (b > 255) b = 255;
      buf[py * HW + px] = __builtin_bswap16(tft.color565(r, g, b));
    }
  }
}

// ---------- Telegram: the bot "Eros" ----------
WiFiClientSecure tgClient;        // encrypted connection
HTTPClient tgHttp;                // speaks HTTP over it, and keeps it open between requests

char msgBuf[400];                 // last message from Ihor (UTF-8 text)
volatile bool newMsg = false;     // Telegram task -> loop: "a message arrived"
volatile bool sendHeart = false;  // loop -> Telegram task: "she tapped"
volatile bool readNotify = false; // loop -> Telegram task: "she opened the message"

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

// returns true if something came (then we look again immediately)
bool tgCheckMessages() {
  static int64_t offset = 0;                     // number of the next message we want
  JsonDocument ask;
  ask["offset"] = offset;
  ask["limit"] = 1;
  ask["allowed_updates"][0] = "message";
  String body, answer;
  serializeJson(ask, body);
  if (tgRequest("getUpdates", body, answer) != 200) return false;

  JsonDocument doc;
  if (deserializeJson(doc, answer)) return false;
  bool got = false;
  for (JsonObject u : doc["result"].as<JsonArray>()) {
    got = true;
    offset = u["update_id"].as<int64_t>() + 1;
    JsonObject m = u["message"];
    bool mine = m["from"]["id"].as<int64_t>() == atoll(MY_CHAT_ID)      // written by Ihor
             && m["chat"]["id"].as<int64_t>() == atoll(MY_CHAT_ID);     // in his private chat with the bot
    const char* text = m["text"] | "";
    Serial.printf("message received, from Ihor: %s\n", mine ? "yes" : "NO");
    if (!mine || !*text || !strcmp(text, "/start")) continue;   // only Ihor can write
    while (newMsg) vTaskDelay(pdMS_TO_TICKS(50));   // loop() is still taking the previous one
    strncpy(msgBuf, text, sizeof(msgBuf) - 1);
    msgBuf[sizeof(msgBuf) - 1] = 0;
    cleanText(msgBuf);
    newMsg = true;
    tgSend("💌 Доставлено на годинник");
  }
  return got;
}

// Ask a free service where our internet address is, and what the time zone is there
bool detectTimezone() {
  WiFiClient net;
  HTTPClient http;
  http.setTimeout(6000);
  if (!http.begin(net, "http://ip-api.com/json/?fields=status,timezone,offset")) return false;
  int code = http.GET();
  String answer = code == 200 ? http.getString() : String();
  http.end();
  JsonDocument doc;
  if (code != 200 || deserializeJson(doc, answer) || doc["status"] != "success") return false;

  const char* name = doc["timezone"] | "";       // for example "Europe/Kyiv"
  long off = doc["offset"] | 0;                  // for example 7200 = 2 hours ahead of UTC
  static const char* const EAST[]    = {"Europe/Kyiv", "Europe/Kiev", "Europe/Bucharest", "Europe/Vilnius", "Europe/Riga",
                                        "Europe/Tallinn", "Europe/Helsinki", "Europe/Sofia", "Europe/Athens"};
  static const char* const CENTRAL[] = {"Europe/Warsaw", "Europe/Berlin", "Europe/Prague", "Europe/Bratislava", "Europe/Vienna",
                                        "Europe/Budapest", "Europe/Rome", "Europe/Paris", "Europe/Madrid", "Europe/Amsterdam",
                                        "Europe/Brussels", "Europe/Zurich", "Europe/Copenhagen", "Europe/Stockholm", "Europe/Oslo"};
  const char* rule = nullptr;                    // rules know the summer/winter switch by themselves
  for (const char* z : EAST)    if (!strcmp(name, z)) rule = TZ_KYIV;
  for (const char* z : CENTRAL) if (!strcmp(name, z)) rule = TZ_WARSAW;
  if (rule) strncpy(tzFound, rule, sizeof(tzFound) - 1);
  else      fixedZone(off, tzFound, sizeof(tzFound));
  tzOffset = off;
  tzChanged = true;
  Serial.printf("time zone: %s, UTC%+.1f\n", name, off / 3600.0f);
  return true;
}

// a rule for "always this many seconds from UTC" (these rules count backwards, so the sign is flipped)
void fixedZone(long off, char* out, size_t size) {
  long a = labs(off);
  snprintf(out, size, "<%c%02ld%02ld>%c%ld:%02ld", off < 0 ? '-' : '+', a / 3600, a / 60 % 60,
           off < 0 ? '+' : '-', a / 3600, a / 60 % 60);
}

// how many seconds ahead of UTC our clock is right now
long clockOffset() {
  time_t t = time(nullptr);
  struct tm l, g;
  localtime_r(&t, &l);
  gmtime_r(&t, &g);
  long d = (l.tm_hour - g.tm_hour) * 3600L + (l.tm_min - g.tm_min) * 60L;
  if (l.tm_yday != g.tm_yday) d += (l.tm_year > g.tm_year || (l.tm_year == g.tm_year && l.tm_yday > g.tm_yday)) ? 86400L : -86400L;
  return d;
}

// runs on the OTHER processor core, so slow internet calls never freeze the heart
void telegramTask(void*) {
  tgClient.useBuiltinCACertBundle();   // only talk to the real Telegram (same trusted list as browsers)
  tgHttp.setReuse(true);               // one connection for everything
  tgHttp.setTimeout(8000);
  uint32_t lastReport = 0;
  uint32_t zoneAt = 0;                 // when to look up the time zone next
  for (;;) {
    bool more = false;
    if (WiFi.status() == WL_CONNECTED) {
      if (tzChoice == "auto" && (int32_t)(millis() - zoneAt) >= 0)
        zoneAt = millis() + (detectTimezone() ? 6 * 3600000UL : 60000UL);   // every 6 hours; after a failure, in 1 min
      if (readNotify && tgSend("👀 Аліска прочитала твоє повідомлення")) readNotify = false;
      if (sendHeart && tgSend("Аліска думає про тебе ❤️")) sendHeart = false;
      more = tgCheckMessages();
    }
    if (millis() - lastReport > 60000) {   // once a minute: how is the memory doing?
      lastReport = millis();
      uint32_t freeMem = heap_caps_get_free_size(MALLOC_CAP_8BIT);
      Serial.printf("free memory %u, biggest block %u\n", (unsigned)freeMem,
                    (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
      if (freeMem < 20000) ESP.restart();  // safety net: a fresh start beats a frozen clock
    }
    vTaskDelay(pdMS_TO_TICKS(more ? 100 : 2000));   // ask Telegram every 2 seconds
  }
}

// ---------- messages waiting to be read ----------
const int MAXQ = 8;               // at most 8 unread messages; after that the oldest one goes
char queue[MAXQ][400];
int qCount = 0, qPos = 0;         // how many there are, and which one she is reading
String pageLine[4];               // the text on the card right now
int pageLines = 0, pageStart = 0, pageNext = 0;
bool hasNext = false;             // the button says "Next" instead of "Close"
char countStr[12] = "";           // "1/2"

void saveQueue() {                // survives power cuts
  char key[4];
  for (int k = 0; k < qCount; k++) { snprintf(key, sizeof(key), "q%d", k); prefs.putString(key, queue[k]); }
  prefs.putInt("qn", qCount);
}

void loadQueue() {
  char key[4];
  int n = prefs.getInt("qn", 0);
  for (int k = 0; k < n && k < MAXQ; k++) {
    snprintf(key, sizeof(key), "q%d", k);
    strncpy(queue[k], prefs.getString(key, "").c_str(), sizeof(queue[k]) - 1);
    qCount++;
  }
}

void dropFirst(int n) {           // forget the n oldest messages
  for (int k = n; k < qCount; k++) memcpy(queue[k - n], queue[k], sizeof(queue[0]));
  qCount -= n;
}

// fill the card: up to 4 lines, word by word, starting at pageStart
void loadPage() {
  const int W = 268;
  String text = queue[qPos];
  int len = text.length(), pos = pageStart;
  strip.setFont(&ukFont);
  strip.setTextSize(1);
  pageLines = 0;
  while (pageLines < 4) {
    while (pos < len && text[pos] == ' ') pos++;
    if (pos >= len) break;
    String line;
    while (pos < len) {
      int sp = text.indexOf(' ', pos);
      if (sp < 0) sp = len;
      String test = line.length() ? line + " " + text.substring(pos, sp) : text.substring(pos, sp);
      if (strip.textWidth(test.c_str()) <= W) { line = test; pos = sp; while (pos < len && text[pos] == ' ') pos++; continue; }
      if (line.length() == 0) {                         // one very long word: cut it letter by letter
        while (pos < sp) {
          int e = pos + 1;
          while (e < sp && ((uint8_t)text[e] & 0xC0) == 0x80) e++;   // Ukrainian letters take 2 bytes
          if (line.length() && strip.textWidth((line + text.substring(pos, e)).c_str()) > W) break;
          line += text.substring(pos, e);
          pos = e;
        }
      }
      break;
    }
    pageLine[pageLines++] = line;
  }
  pageNext = pos;
  hasNext = pageNext < len || qPos + 1 < qCount;
  if (qCount > 1) snprintf(countStr, sizeof(countStr), "%d/%d", qPos + 1, qCount);
  else countStr[0] = 0;
}

// ---------- drawing ----------
char timeStr[6] = "", dateStr[20] = "", daysStr[30] = "";
float openE = 0;                  // 0 = clock screen, 1 = message open, in between = moving

float lerpf(float a, float b, float t) { return a + (b - a) * t; }
float clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
uint16_t rgb(const uint8_t c[3]) { return tft.color565(c[0], c[1], c[2]); }
uint16_t blend(const uint8_t a[3], const uint8_t b[3], float t) {
  return tft.color565(mix(a[0], b[0], t), mix(a[1], b[1], t), mix(a[2], b[2], t));
}
const uint8_t WHITE_C[3] = {255, 255, 255};

// draw the part of the screen that starts at row "top"
void drawStrip(int top) {
  float e = openE;
  uint16_t bg = rgb(bgC);
  strip.fillSprite(bg);

  float a = clamp01(1 - e * 3);                       // date and counter fade out first
  if (a > 0) {
    strip.setFont(&ukFont);
    strip.setTextSize(1);
    strip.setTextDatum(middle_center);
    strip.setTextColor(blend(bgC, WHITE_C, a));
    strip.drawString(dateStr, 160, 190 - top);
    strip.drawString(daysStr, 160, 213 - top);
  }

  if (qCount > 0 || e > 0) {                          // small bubble that grows into the card
    const uint8_t* from = qCount > 0 ? topC : bgC;    // nothing left to read: melt into the background
    int x = lerpf(226, 10, e), y = lerpf(12, 56, e), w = lerpf(52, 300, e), h = lerpf(34, 176, e);
    if (qCount > 0 && e < 0.25f)
      strip.fillTriangle(224, 50 - top, 230, 30 - top, 247, 44 - top, rgb(topC));   // its little tail
    strip.fillSmoothRoundRect(x, y - top, w, h, 16, blend(from, cardC, clamp01(e * 2)));
    if (qCount > 0 && e < 0.15f) {
      if (qCount == 1) for (int k = -1; k <= 1; k++) strip.fillSmoothCircle(252 + k * 11, 29 - top, 3, rgb(botC));
      else {                                          // several messages: show how many
        char n[4]; snprintf(n, sizeof(n), "%d", qCount);
        strip.setFont(&ukFont);
        strip.setTextColor(rgb(botC));
        strip.drawString(n, 252, 29 - top);
      }
    }
    float b = clamp01((e - 0.7f) / 0.3f);             // text appears when the card is almost there
    if (b > 0) {
      uint16_t txt = blend(cardC, WHITE_C, b);
      strip.setFont(&ukFont);
      strip.setTextColor(txt);
      strip.setTextDatum(middle_left);
      strip.drawString("From Ihor", 26, 72 - top);
      for (int k = 0; k < pageLines; k++)
        strip.drawString(pageLine[k].c_str(), 26, 97 + (4 - pageLines) * 12 + k * 24 - top);
      strip.setTextDatum(middle_right);
      strip.drawString(countStr, 294, 72 - top);
      strip.fillSmoothRoundRect(24, 186 - top, 272, 38, 16, blend(cardC, btnC, b));
      strip.setTextColor(blend(btnC, WHITE_C, b));
      strip.setTextDatum(middle_center);
      strip.drawString(hasNext ? "Next" : "Close", hasNext ? 160 : 170, 205 - top);
      if (!hasNext) {                                 // the x next to "Close"
        strip.drawWideLine(127, 200 - top, 137, 210 - top, 1, blend(btnC, WHITE_C, b));
        strip.drawWideLine(137, 200 - top, 127, 210 - top, 1, blend(btnC, WHITE_C, b));
      }
    }
  }

  strip.setTextDatum(middle_center);                  // the time flies to the top right corner
  strip.setTextColor(TFT_WHITE);
  if (e >= 1) { strip.setFont(&fonts::Orbitron_Light_24); strip.setTextSize(1); }
  else        { strip.setFont(&fonts::Orbitron_Light_32); strip.setTextSize(lerpf(1.0f, 0.75f, e)); }
  strip.drawString(timeStr, lerpf(160, 262, e), lerpf(150, 28, e) - top);
  strip.setTextSize(1);

  heart.pushSprite(&strip, (int)lerpf(160, 35, e) - HW / 2, (int)lerpf(66, 28, e) - HH / 2 - top, bg);
  strip.pushSprite(0, top);
  tft.waitDMA();      // it is sent in the background: wait, or the next strip would overwrite it
}

void drawScreen() {
  tft.startWrite();
  for (int top = 0; top < 240; top += STRIP_H) drawStrip(top);
  tft.endWrite();
}

// nothing else changed: refresh only the heart (much faster)
void drawHeartOnly() {
  if (openE <= 0) heart.pushSprite(160 - HW / 2, 66 - HH / 2);
  else {
    tft.setClipRect(8, 2, 54, 52);
    heart.pushSprite(35 - HW / 2, 28 - HH / 2);
    tft.clearClipRect();
  }
  tft.waitDMA();      // same here: do not touch the heart until it is sent
}

void updateTexts(struct tm& now) {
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
  snprintf(daysStr, sizeof(daysStr), "%ld days together", passedDays);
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
  tzChoice = prefs.getString("tzmode", "auto"); // default: find it by the internet address
  loadQueue();                                 // messages that were waiting before the power went out

  wm.addParameter(&tzParam);
  wm.setAPCallback(onPortalStart);
  wm.setSaveParamsCallback(onSaveParams);

  connectWifi();                               // Wi-Fi FIRST: it needs a lot of memory
  String tz = tzChoice == "warsaw" ? String(TZ_WARSAW) : tzChoice == "kyiv" ? String(TZ_KYIV)
            : prefs.getString("tzrule", TZ_KYIV);          // auto: start with the last one we found
  configTzTime(tz.c_str(), "pool.ntp.org", "time.google.com");

  // then the heart and the sprites, from the memory that is left
  heart.setColorDepth(16);
  heart.createSprite(HW, HH);
  strip.setColorDepth(16);
  strip.createSprite(320, STRIP_H);
  ukData.set(font_uk, sizeof(font_uk));
  ukFont.loadFont(&ukData);                    // our Ukrainian font
  Serial.printf("usable memory: %u, biggest block %u\n",
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));

  // Telegram runs in the background on core 0 (the heart runs on core 1)
  xTaskCreatePinnedToCore(telegramTask, "telegram", 12288, nullptr, 1, nullptr, 0);
  tft.fillScreen(TFT_BLACK);
}

void loop() {
  struct tm now;
  if (!getLocalTime(&now, 0)) return;       // no time yet: try again

  static bool isOpen = false;               // is the message card open (or opening)?
  static bool redraw = true;
  static uint32_t animStart = 0, openedAt = 0;
  static float animFrom = 0;

  // ----- a message arrived -----
  if (newMsg) {
    if (qCount == MAXQ) { dropFirst(1); if (qPos > 0) qPos--; }
    memcpy(queue[qCount++], msgBuf, sizeof(msgBuf));
    newMsg = false;
    saveQueue();
    if (isOpen) loadPage();                 // "Close" may become "Next"
    redraw = true;
  }

  // ----- the time zone was found -----
  if (tzChanged) {
    tzChanged = false;
    setenv("TZ", tzFound, 1);
    tzset();
    if (clockOffset() != tzOffset) {        // our summer/winter rule is out of date: trust the internet
      fixedZone(tzOffset, tzFound, sizeof(tzFound));
      setenv("TZ", tzFound, 1);
      tzset();
    }
    if (prefs.getString("tzrule", "") != tzFound) prefs.putString("tzrule", tzFound);
    lastMinute = -1;
    return;                                 // read the time again with the new zone
  }

  // ----- taps (one tap = finger down; holding it does nothing more) -----
  static uint32_t lastTap = 0, lastTouch = 0;
  int32_t tx, ty;
  bool close = false;
  if (tft.getTouch(&tx, &ty)) {
    bool newTap = millis() - lastTouch > 150 && millis() - lastTap > 400;
    lastTouch = millis();
    if (newTap) {
      lastTap = millis();
      if (isOpen) {
        openedAt = millis();
        if (openE < 1) { }                                      // still opening: ignore
        else if (!hasNext) close = true;
        else {
          if (pageNext < (int)strlen(queue[qPos])) pageStart = pageNext;   // the rest of a long message
          else { qPos++; pageStart = 0; }                                  // the next message
          loadPage();
          redraw = true;
        }
      } else if (qCount > 0) {              // open the first message
        isOpen = true;
        qPos = 0; pageStart = 0;
        loadPage();
        animFrom = openE; animStart = openedAt = millis();
        readNotify = true;                  // tell Ihor she has read it
      } else {
        sendHeart = true;                   // nothing to read: "Aliska is thinking of you"
      }
    }
  }
  if (isOpen && millis() - openedAt > 180000) close = true;     // forgotten: close after 3 min
  if (close) {
    isOpen = false;
    dropFirst(qPos + 1);                    // everything she has seen
    qPos = 0;
    saveQueue();
    animFrom = openE; animStart = millis();
  }
  
  

  int minuteOfDay = now.tm_hour * 60 + now.tm_min;

  if (minuteOfDay != lastMinute) {
    lastMinute = minuteOfDay;
    updatePalette(minuteOfDay);
    updateTexts(now);
    int light = 200;                                                                 // day
    if (minuteOfDay >= 1320 || minuteOfDay < 360) light = 60;                        // night: 22:00-6:00
    else if (minuteOfDay >= 1260) light = map(minuteOfDay, 1260, 1320, 200, 60);     // 21:00-22:00: slowly down
    else if (minuteOfDay < 420)   light = map(minuteOfDay, 360, 420, 60, 200);       // 6:00-7:00: slowly up
    tft.setBrightness(light);
    redraw = true;
  }

  // ----- animation: starts slowly, speeds up, stops softly -----
  float target = isOpen ? 1 : 0;
  if (openE != target) {
    float t = clamp01((millis() - animStart) / 700.0f);
    float k = t < 0.5f ? 4 * t * t * t : 1 - powf(2 - 2 * t, 3) / 2;
    openE = t >= 1 ? target : lerpf(animFrom, target, k);
    redraw = true;
  }

  // ----- draw -----
  static float turn = 0;                    // 0..1 = half a circle
  static uint32_t lastDraw = 0;
  static int lastFrame = -1;
  uint32_t ms = millis();
  bool tapped = lastTap && ms - lastTap < 1200 && !isOpen;
  turn += (ms - lastDraw) / 1000.0f * (tapped ? 1.6f : 0.35f);   // spins faster for a moment after a tap
  turn -= floorf(turn);
  lastDraw = ms;
  int frame = (int)(turn * HEART_FRAMES) % HEART_FRAMES;
  if (frame == lastFrame && !redraw) { delay(2); return; }       // same picture: nothing to do
  lastFrame = frame;
  drawHeart(frame, lerpf(1.0f, 0.36f, openE));
  if (redraw) { redraw = false; drawScreen(); }
  else drawHeartOnly();
}
