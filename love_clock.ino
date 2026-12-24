#include "secrets.h"
#include <LittleFS.h>         // file storage inside the chip: her photos live here
#define LGFX_USE_V1
#include <LovyanGFX.hpp>
#include <lgfx/utility/lgfx_tjpgd.h>   // the part of the screen library that unpacks JPEG files
#include <WiFiManager.h>
#include <Preferences.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include "font_uk.h"          // our font with Ukrainian letters
#include "font_small.h"       // the same font, smaller: for long words
#include "font_big.h"         // the same font, bigger: for the opening
#include "emoji.h"            // colour emoji for the opening
#include "heart_frames.h"     // the pictures of the turning heart, packed

// ========== WORDS: change them here ==========
// The opening. \n = new line. The number is a picture from emoji.h, -1 = no picture
// (its big font has only Ukrainian letters, digits and . , ! ? - to take less memory)
struct Intro { const char* text; int emoji; };
const Intro INTRO[] = {
  {"Привіт, Аліско!", 0},
  {"Ігор зробив мене\nспеціально для тебе", 1},
  {"Він просив мене\nпереказати, що...", 2},
  {"Він тебе неймовірно\nсильно любить", 3},
  {"А також дуже сильно\nпишається тобою", 4},
  {"Це ваше перше\nРіздво разом", 5},
  {"Тепер я буду\nтвоїм помічником", 6},
  {"Тож приємно\nпознайомитись!", 7},
};
// Special days: day, month, text (the 22nd of every month is made in updateTexts)
struct Special { int day, month; const char* text; };
const Special SPECIAL[] = {
  {24, 12, "З Різдвом, Аліско ❤"},
  {25, 12, "З Різдвом, Аліско ❤"},
  { 1,  1, "З Новим роком, Аліско ❤"},
  {13,  1, "З Днем народження, Аліско ❤"},
  {14,  2, "З Днем закоханих, Аліско ❤"},
  { 8,  3, "З 8 Березня, Аліско ❤"},
};
// =============================================

// Kyiv time with automatic summer/winter switch
const char* TZ_KYIV   = "EET-2EEST,M3.5.0/3,M10.5.0/4";
const char* TZ_WARSAW = "CET-1CEST,M3.5.0,M10.5.0/3";

Preferences prefs;      // permanent storage (survives power cuts)
WiFiManager wm;         // the setup portal
String tzChoice;        // "auto", "kyiv" or "warsaw"

const char tzHtml[] =
  "<p><b>Часовий пояс:</b></p>"
  "<input type='radio' name='tz' value='auto' checked> Автоматично<br>"
  "<input type='radio' name='tz' value='kyiv'> Київ<br>"
  "<input type='radio' name='tz' value='warsaw'> Варшава";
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
lgfx::PointerWrapper ukData;
lgfx::VLWfont ukFont;        // our font with Ukrainian letters
lgfx::PointerWrapper smallData;
lgfx::VLWfont smallFont;     // a real smaller font: shrinking the normal one loses pixels and breaks the letters

// Where is the finger? This touchscreen reports y upside down and squeezed (top = 133, bottom = 0),
// and x a little to the left. The numbers come from real touches on buttons whose places we know.
bool readTouch(int32_t& x, int32_t& y) {
  if (!tft.getTouch(&x, &y)) return false;
  x = constrain((long)(3 + x * 1.055f), 0L, 319L);
  y = constrain((long)(242 - y * 1.82f), 0L, 239L);
  return true;
}

void showMsg(const char* line1, const char* line2) {
  tft.fillScreen(TFT_BLACK);
  tft.setFont(&ukFont);
  tft.setTextDatum(middle_center);
  tft.setTextSize(1);
  tft.setTextColor(TFT_WHITE);
  tft.drawString(line1, 160, 104);
  tft.drawString(line2, 160, 134);
}

// runs when the portal starts: tell her what to do
void onPortalStart(WiFiManager* m) {
  showMsg("Під'єднай телефон до Wi-Fi", "LoveClock-Setup");
}

// runs when she presses Save on the page
void onSaveParams() {
  tzChoice = wm.server->arg("tz");
  prefs.putString("tzmode", tzChoice);
}

LGFX_Sprite heart(&tft);    // off-screen canvas for the heart
LGFX_Sprite strip(&tft);    // 1/6 of the screen: everything is drawn here first, so nothing flickers
const int STRIP_H = 40;
const int HW = 120, HH = 108;       // heart size in pixels
uint8_t topC[3], botC[3], bgC[3], cardC[3], btnC[3];   // current colours
int lastMinute = -1;
TaskHandle_t clockTask;                               // the task that runs loop()
volatile uint32_t heartUs = 0, heartCount = 0;          // for the log: time for one picture, pictures drawn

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
// It works like a flipbook: tools/make_heart.cpp calculated the pictures of the turning heart on a PC,
// and the clock only lights and colours them. The pictures are packed: 204 KB instead of 1164. How?
// 1. The heart is symmetrical, so 49 pictures are enough: the other half of the turn is the same in a mirror.
// 2. A point holds the direction in which the heart looks there: u = left/right, v = up/down, from -127 to 127.
//    Neighbours look almost the same way, so we make a guess from them and store only the small difference.

// The heart is drawn 33 times a second, so from here to "pop_options" we ask the compiler for fast code.
// (Arduino normally asks for short code, which is slower.)
#pragma GCC push_options
#pragma GCC optimize ("O2")

// A tiny fixed pattern, added before rounding: it hides the steps between colours ("dithering")
const uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

// Unpacks one picture, row by row. Each point of "line" = light (7 bits) | shine (5 bits) | alpha (4 bits).
// alpha = how much of the pixel is covered by the heart. That is what makes the edges smooth.
struct HeartReader {
  const uint8_t* d;                       // the next byte...
  bool second;                            // ...and are we in its second half?
  bool mirror;
  int y = -1;                             // which row is in "line" now
  uint16_t line[HW];
  int8_t u[2][HW + 1], v[2][HW + 1];      // the directions in this row and in the row above
  bool on[2][HW + 1];                     // is the heart there?   (+1: an empty place to the left of the first point)

  HeartReader(int frame) {
    mirror = frame > HEART_FRAMES / 2;
    d = heartData + heartStart[mirror ? HEART_FRAMES - frame : frame];
    memset(on, 0, sizeof(on));
  }

  int half() {                            // the next half of a byte: 0..15
    second = !second;
    return second ? *d >> 4 : *d++ & 15;
  }

  void next() {
    y++;
    int8_t *U = u[y & 1] + 1, *V = v[y & 1] + 1;                  // this row
    int8_t *upU = u[~y & 1] + 1, *upV = v[~y & 1] + 1;            // the row above
    bool *here = on[y & 1] + 1, *above = on[~y & 1] + 1;
    memset(on[y & 1], 0, HW + 1);
    memset(line, 0, sizeof(line));
    int x = d[0], end = x + d[1];                                 // a row starts with: first column, how many columns
    d += 2;
    second = false;
    for (; x < end; x++) {
      // 0..8 = a tiny difference. 9..14 = one more half follows: a bigger difference, or a soft edge. 15 = no difference, u and v follow
      int alpha = 15, n = half(), more = n > 8 && n < 15 ? (n - 9) * 16 + half() : -1;
      if (more > 80) {                                            // a soft edge: first alpha, then the direction as usual
        alpha = more - 81;
        if (!alpha) continue;
        n = half();
        more = n > 8 && n < 15 ? (n - 9) * 16 + half() : -1;
      }
      int a = 0, b = 0;                                           // the direction
      if (n == 15) {
        a = half() << 4; a |= half(); a = (int8_t)a;
        b = half() << 4; b |= half(); b = (int8_t)b;
      } else {
        if (here[x - 1] && above[x] && above[x - 1]) {            // the guess: it goes on like the neighbours
          a = U[x - 1] + upU[x] - upU[x - 1];
          b = V[x - 1] + upV[x] - upV[x - 1];
        }
        else if (above[x])    { a = upU[x];    b = upV[x]; }
        else if (here[x - 1]) { a = U[x - 1];  b = V[x - 1]; }
        a += more < 0 ? n / 3 - 1 : more / 9 - 4;                 // plus the stored difference
        b += more < 0 ? n % 3 - 1 : more % 9 - 4;
      }
      U[x] = a; V[x] = b; here[x] = true;

      // How much does this point look towards the light, and towards the shine? 32768 = straight at it.
      // (u, v on a flat map -> a direction in space: (2u, 2v, 1 - u*u - v*v) / (1 + u*u + v*v), and 127 means 1.0)
      int s = a * a + b * b, k = (1 << 29) / (16129 + s), m = mirror ? -a : a;
      int light = (254 * (-128 * m + 154 * b) + 159 * (16129 - s) >> 8) * k >> 14;
      int shine = (254 *  (-71 * m +  86 * b) + 231 * (16129 - s) >> 8) * k >> 14;
      light += 8192;
      light = 387 + (light > 0 ? light * 1239 >> 15 : 0);         // never completely dark. 110 * 16 = normal
      if (shine < 23000) shine = 0;
      else {
        for (int i = 0; i < 4; i++) shine = shine * shine >> 15;  // to the power of 16: small and sharp
        shine = shine * 496 >> 15;
        if (shine > 496) shine = 496;                             // 31 * 16 is the most that fits into 5 bits
      }
      int px = mirror ? HW - 1 - x : x, di = BAYER[y & 3][px & 3];
      line[px] = (light + di >> 4) << 9 | (shine + di >> 4) << 4 | alpha;
    }
    if (second) d++;                                              // every row starts with a whole byte
  }
};

// turn one point into a colour. grad = the colour of the gradient at this place, 256 times bigger
inline void shadePixel(uint16_t p, const uint16_t grad[3], int out[3]) {
  int light = p >> 9, shine = (p >> 4) & 31;      // light 110 = normal
  shine = shine * shine / 5;
  for (int c = 0; c < 3; c++) out[c] = grad[c] * light / (256 * 110) + shine;
}

// red, green, blue 0..255 -> 16 bits for the screen, with the dither pattern
inline uint16_t packPixel(const int c[3], int x, int y) {
  int k = BAYER[y & 3][x & 3], r = c[0] + k / 2, g = c[1] + k / 4, b = c[2] + k / 2;
  if (r > 255) r = 255;
  if (g > 255) g = 255;
  if (b > 255) b = 255;
  return __builtin_bswap16((r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3);     // sprites store colours byte-swapped
}

// draw picture number "frame" into the heart sprite. size 1 = full size, 0.36 = small
void drawHeart(int frame, float size) {
  uint16_t* buf = (uint16_t*)heart.getBuffer();
  if (!buf) return;
  uint16_t bg = __builtin_bswap16(tft.color565(bgC[0], bgC[1], bgC[2]));
  uint16_t grad[256][3];                         // the gradient: light colour in the top left corner, deep in the bottom right
  for (int t = 0; t < 256; t++)
    for (int c = 0; c < 3; c++) grad[t][c] = topC[c] * (256 - t) + botC[c] * t;
  HeartReader picture(frame);
  int c[3];

  if (size > 0.99f) {                            // full size, the usual case: point by point
    for (int y = 0; y < HH; y++) {
      picture.next();
      for (int x = 0; x < HW; x++) {
        uint16_t p = picture.line[x];
        int al = p & 15;
        if (!al) { *buf++ = bg; continue; }
        shadePixel(p, grad[(x * 128) / HW + (y * 128) / HH], c);
        for (int i = 0; i < 3; i++) {
          if (c[i] > 255) c[i] = 255;
          if (al < 15) c[i] = (c[i] * al + bgC[i] * (15 - al)) / 15;         // the edge: mix with the background
        }
        *buf++ = packPixel(c, x, y);
      }
    }
    return;
  }

  // a smaller heart: every pixel is the average of n x n points
  int n = size > 0.6f ? 2 : 3;
  int step = 65536 / (size * n), half = step / 2;
  uint16_t rows[3][HW];                          // the rows we need for one line on the screen
  int rowY[3];
  for (int py = 0; py < HH; py++) {
    for (int sy = 0; sy < n; sy++) {
      int y = HH / 2 + (((py - HH / 2) * n + sy) * step + half >> 16);
      rowY[sy] = y;
      if (y < 0 || y >= HH) continue;
      while (picture.y < y) picture.next();
      memcpy(rows[sy], picture.line, sizeof(rows[sy]));
    }
    for (int px = 0; px < HW; px++) {
      int sum[3] = {0, 0, 0}, cover = 0;
      for (int sy = 0; sy < n; sy++) {
        int y = rowY[sy];
        if (y < 0 || y >= HH) continue;
        for (int sx = 0; sx < n; sx++) {
          int x = HW / 2 + (((px - HW / 2) * n + sx) * step + half >> 16);
          if (x < 0 || x >= HW) continue;
          int al = rows[sy][x] & 15;
          if (!al) continue;
          shadePixel(rows[sy][x], grad[(x * 128) / HW + (y * 128) / HH], c);
          for (int i = 0; i < 3; i++) sum[i] += (c[i] > 255 ? 255 : c[i]) * al;
          cover += al;
        }
      }
      if (!cover) { *buf++ = bg; continue; }
      int full = 15 * n * n;
      for (int i = 0; i < 3; i++) c[i] = (sum[i] + bgC[i] * (full - cover)) / full;
      *buf++ = packPixel(c, px, py);
    }
  }
}
#pragma GCC pop_options

// ---------- Telegram: the bot "Eros" ----------
WiFiClientSecure tgClient;        // encrypted connection
HTTPClient tgHttp;                // speaks HTTP over it, and keeps it open between requests

char msgBuf[400];                 // last message from Ihor (UTF-8 text)
volatile bool newMsg = false;     // Telegram task -> loop: "a message arrived"
volatile bool sendHeart = false;  // loop -> Telegram task: "she tapped"
volatile bool readNotify = false; // loop -> Telegram task: "she opened the message"
volatile bool sendLove = false;   // loop -> Telegram task: "she pressed the heart button"
volatile bool introNow = false;   // Telegram task -> loop: play the opening now

// ---------- photos ----------
// Every photo has its own number that never changes: photo 7 is the file /p7.jpg, and /i7.txt keeps its
// Telegram id, so that the bot can send it back to Ihor. photoIds holds the numbers, from the oldest to the newest.
const int MAXP = 60;                          // the storage is usually full earlier: about 25-30 real photos
int32_t photoIds[MAXP];
volatile int photoCount = 0;
int photoNextId = 0;
bool storageOK = false;
portMUX_TYPE photoLock = portMUX_INITIALIZER_UNLOCKED;   // two cores use the list: one at a time
const char PHOTO_MARK = 1, PHOTO_END = 2;     // a message with a photo: mark, number, end, text

void photoPath(int id, char* out, size_t size) { snprintf(out, size, "/p%d.jpg", id); }

void savePhotoList() {
  prefs.putBytes("pids", photoIds, sizeof(photoIds));
  prefs.putInt("pcount", photoCount);
  prefs.putInt("pnid", photoNextId);
}

void loadPhotoList() {
  if (prefs.isKey("pcount")) {
    prefs.getBytes("pids", photoIds, sizeof(photoIds));
    photoNextId = prefs.getInt("pnid", 0);
    photoCount = prefs.getInt("pcount", 0);
  } else {                                    // photos from the previous version of this program
    int n = prefs.getInt("pn", 0), next = prefs.getInt("pnext", 0);
    for (int k = 0; k < n; k++) photoIds[k] = (next - n + k + 50) % 25;
    photoNextId = 25;
    photoCount = n;
    savePhotoList();
  }
}

// where a photo is in the list, -1 = not there any more
int findPhoto(int id) {
  int found = -1;
  portENTER_CRITICAL(&photoLock);
  for (int k = 0; k < photoCount; k++) if (photoIds[k] == id) found = k;
  portEXIT_CRITICAL(&photoLock);
  return found;
}

bool removePhoto(int id) {
  int k = findPhoto(id);
  if (k < 0) return false;
  portENTER_CRITICAL(&photoLock);
  for (int j = k; j + 1 < photoCount; j++) photoIds[j] = photoIds[j + 1];
  photoCount = photoCount - 1;
  portEXIT_CRITICAL(&photoLock);
  savePhotoList();
  char path[16];
  photoPath(id, path, sizeof(path));
  LittleFS.remove(path);
  snprintf(path, sizeof(path), "/i%d.txt", id);
  if (LittleFS.exists(path)) LittleFS.remove(path);
  return true;
}

// draw a JPEG file on the screen or on a sprite
template <class G> bool jpgTo(G& g, const char* path, int x, int y, float scale) {
  return g.drawJpgFile(LittleFS, path, x, y, g.width(), g.height(), 0, 0, scale, scale);
}

// read the size from the start of a JPEG file. false = not a kind of JPEG we can draw
bool jpegSize(const char* path, int& w, int& h) {
  File f = LittleFS.open(path, "r");
  if (!f) return false;
  uint8_t b[9];
  bool ok = false;
  if (f.read(b, 2) == 2 && b[0] == 0xFF && b[1] == 0xD8) {
    while (f.read(b, 4) == 4 && b[0] == 0xFF) {          // blocks: FF, type, length
      int len = b[2] << 8 | b[3];
      if (b[1] == 0xC0 || b[1] == 0xC1) {                // normal JPEG: height and width are inside
        if (f.read(b, 5) == 5) { h = b[1] << 8 | b[2]; w = b[3] << 8 | b[4]; ok = w > 0 && h > 0; }
        break;
      }
      if (b[1] == 0xC2 || b[1] == 0xDA) break;           // "progressive" JPEG: the library can't draw it
      f.seek(f.position() + len - 2);
    }
  }
  f.close();
  return ok;
}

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

// put a message into msgBuf for loop()
void deliver(const String& text) {
  while (newMsg) vTaskDelay(pdMS_TO_TICKS(50));   // loop() is still taking the previous one
  strncpy(msgBuf, text.c_str(), sizeof(msgBuf) - 1);
  msgBuf[sizeof(msgBuf) - 1] = 0;
  cleanText(msgBuf);
  newMsg = true;
}

// download a file from Telegram into our storage
bool tgDownload(const String& fileId, const char* path) {
  String body, answer;
  { JsonDocument ask; ask["file_id"] = fileId; serializeJson(ask, body); }
  if (tgRequest("getFile", body, answer) != 200) return false;
  String url = String("https://api.telegram.org/file/bot") + BOT_TOKEN + "/";
  { JsonDocument doc;
    if (deserializeJson(doc, answer)) return false;
    url += doc["result"]["file_path"] | ""; }
  answer = String();
  if (!tgHttp.begin(tgClient, url)) return false;
  bool ok = false;
  int code = tgHttp.GET(), size = tgHttp.getSize();
  if (code == 200 && size > 0 && size < 80000) {
    File f = LittleFS.open(path, "w");
    if (f) { ok = tgHttp.writeToStream(&f) == size; f.close(); }
  }
  tgHttp.end();
  if (!ok) tgClient.stop();
  Serial.printf("photo: code %d, %d bytes, %s\n", code, size, ok ? "saved" : "FAILED");
  return ok;
}

// a photo from Ihor. group = album number: an album makes only one message on her screen
void takePhoto(const String& fileId, const String& caption, const String& group) {
  static String lastGroup;                     // the last album, and did it have a text?
  static bool groupText = false;
  if (!storageOK) { tgSend("⚠️ Пам'ять для фото не працює"); return; }
  if (photoCount >= MAXP || LittleFS.totalBytes() - LittleFS.usedBytes() < 80000) {      // full: never throw photos away silently
    static uint32_t toldAt = 0;
    if (toldAt == 0 || millis() - toldAt > 20000) {              // for an album: tell it only once
      char full[420];
      snprintf(full, sizeof(full), "📦 Пам'ять для фото заповнена (%d фото), це фото не збережено.\n\nВидалити 5 найстаріших: /remove_oldest\nВибрати самому: /photos", (int)photoCount);
      tgSend(full);
    }
    toldAt = millis();
    return;
  }
  int w, h;
  if (!tgDownload(fileId, "/new.jpg") || !jpegSize("/new.jpg", w, h)) {
    tgSend("⚠️ Не вийшло зберегти це фото. Спробуй ще раз");
    return;
  }
  int id = photoNextId;
  char path[16];
  photoPath(id, path, sizeof(path));
  LittleFS.remove(path);
  if (!LittleFS.rename("/new.jpg", path)) { tgSend("⚠️ Не вийшло зберегти це фото"); return; }
  snprintf(path, sizeof(path), "/i%d.txt", id);
  File f = LittleFS.open(path, "w");
  if (f) { f.print(fileId); f.close(); }
  portENTER_CRITICAL(&photoLock);
  photoIds[photoCount] = id;
  photoCount = photoCount + 1;
  portEXIT_CRITICAL(&photoLock);
  photoNextId = id + 1;
  savePhotoList();
  // A photo with a text is a message of its own. Photos without a text get ",1" after the number:
  // loop() counts them together, "Я надіслав тобі 12 фото"
  bool sameAlbum = group.length() && group == lastGroup;
  if (!sameAlbum) groupText = caption.length() > 0;
  if (caption.length()) deliver(String(PHOTO_MARK) + String(id) + String(PHOTO_END) + caption);
  else if (!(sameAlbum && groupText)) deliver(String(PHOTO_MARK) + String(id) + ",1" + String(PHOTO_END) + "Я надіслав тобі фото ❤");
  lastGroup = group;
  char reply[120];
  snprintf(reply, sizeof(reply), "📷 Збережено. Фото на годиннику: %d, вільно %d%%", (int)photoCount,
           (int)((LittleFS.totalBytes() - LittleFS.usedBytes()) * 100 / LittleFS.totalBytes()));
  tgSend(reply);
}

// send every photo back to Ihor, each with a command that removes it
void listPhotos() {
  if (photoCount == 0) { tgSend("На годиннику немає фото"); return; }
  int32_t ids[MAXP];
  int n = photoCount;
  memcpy(ids, photoIds, sizeof(ids));
  for (int k = 0; k < n; k++) {
    char path[16], caption[80];
    snprintf(path, sizeof(path), "/i%d.txt", (int)ids[k]);
    snprintf(caption, sizeof(caption), "Фото %d з %d\nВидалити: /remove_%d", k + 1, n, (int)ids[k]);
    String fileId;
    if (LittleFS.exists(path)) { File f = LittleFS.open(path, "r"); fileId = f.readString(); f.close(); }
    bool sent = false;
    if (fileId.length()) {
      JsonDocument doc;
      doc["chat_id"] = MY_CHAT_ID;
      doc["photo"] = fileId;
      doc["caption"] = caption;
      String body, answer;
      serializeJson(doc, body);
      sent = tgRequest("sendPhoto", body, answer) == 200;
    }
    if (!sent) tgSend(caption);
    vTaskDelay(pdMS_TO_TICKS(400));              // not too fast, or Telegram refuses
  }
  tgSend("Видалити всі: /remove_all");
}

// the list of commands behind the "Menu" button in Ihor's chat with the bot
bool sendMenu() {
  String body = String("{\"scope\":{\"type\":\"chat\",\"chat_id\":") + MY_CHAT_ID + "},\"commands\":["
    "{\"command\":\"reason\",\"description\":\"Маленьке нагадування\"},"
    "{\"command\":\"reasons\",\"description\":\"Які нагадування ще чекають\"},"
    "{\"command\":\"add_special_day\",\"description\":\"Додати особливий день\"},"
    "{\"command\":\"write_text_to_day\",\"description\":\"Змінити текст особливого дня\"},"
    "{\"command\":\"special_days\",\"description\":\"Усі особливі дні\"},"
    "{\"command\":\"meet\",\"description\":\"Відлік до зустрічі\"},"
    "{\"command\":\"remove_meet\",\"description\":\"Прибрати відлік\"},"
    "{\"command\":\"day\",\"description\":\"Показати інший день на 5 хвилин\"},"
    "{\"command\":\"photos\",\"description\":\"Показати всі фото на годиннику\"},"
    "{\"command\":\"remove\",\"description\":\"Видалити фото\"},"
    "{\"command\":\"intro\",\"description\":\"Показати заставку зараз\"},"
    "{\"command\":\"gift\",\"description\":\"Підготувати як подарунок\"}]}";
  String answer;
  return tgRequest("setMyCommands", body, answer) == 200;
}

// ---------- little reminders (/reason) ----------
// Every reminder is a file: /r0.txt, /r1.txt... reasonIds holds the numbers of those she hasn't read yet,
// from the oldest to the newest. Each of the first 6 has its own small heart on the screen.
const int MAX_REASONS = 30, REASON_LETTERS = 180;
int32_t reasonIds[MAX_REASONS];
volatile int reasonCount = 0;
int reasonNext = 0;                   // the number for the next new one
volatile int reasonOpen = -1;         // the one on the scratch card now
volatile uint32_t reasonVersion = 1;  // grows when the list changes, so loop() knows it must look again
volatile bool reasonOn = false;       // the scratch card is on the screen
volatile bool reasonRead = false;     // loop -> Telegram task: "she has read it"
bool askedReason = false;             // Ihor wrote /reason: his next message is the reminder

String loadReason(int id) {
  char path[16];
  snprintf(path, sizeof(path), "/r%d.txt", id);
  if (!LittleFS.exists(path)) return String();
  File f = LittleFS.open(path, "r");
  String text = f.readString();
  f.close();
  return text;
}

void deleteReason(int id) {
  char path[16];
  snprintf(path, sizeof(path), "/r%d.txt", id);
  if (LittleFS.exists(path)) LittleFS.remove(path);
}

// after a start: which reminders are still in the storage?
void loadReasonList() {
  reasonNext = prefs.getInt("rnext", 0);
  for (int id = prefs.getInt("rfirst", 0); id < reasonNext && reasonCount < MAX_REASONS; id++) {
    char path[16];
    snprintf(path, sizeof(path), "/r%d.txt", id);
    if (LittleFS.exists(path)) { reasonIds[reasonCount] = id; reasonCount = reasonCount + 1; }
  }
}

// take one out of the list and delete its file
void dropReason(int id) {
  portENTER_CRITICAL(&photoLock);
  int k = 0;
  while (k < reasonCount && reasonIds[k] != id) k++;
  if (k < reasonCount) {
    for (; k + 1 < reasonCount; k++) reasonIds[k] = reasonIds[k + 1];
    reasonCount = reasonCount - 1;
  }
  portEXIT_CRITICAL(&photoLock);
  prefs.putInt("rfirst", reasonCount ? reasonIds[0] : reasonNext);
  deleteReason(id);
  reasonVersion = reasonVersion + 1;
}

void addReason(const String& text) {
  static char buf[800];
  char reply[120], path[16];
  strncpy(buf, text.c_str(), sizeof(buf) - 1);
  buf[sizeof(buf) - 1] = 0;
  cleanText(buf);
  int letters = 0;
  for (char* c = buf; *c; c++) if ((*c & 0xC0) != 0x80) letters++;       // Ukrainian letters take 2 bytes
  if (letters == 0) { askedReason = true; tgSend("Тут немає тексту. Напиши нагадування словами"); return; }
  if (letters > REASON_LETTERS) {
    askedReason = true;
    snprintf(reply, sizeof(reply), "Задовге: %d символів, а вміщується %d. Напиши коротше", letters, REASON_LETTERS);
    tgSend(reply);
    return;
  }
  if (reasonCount >= MAX_REASONS) { tgSend("⚠️ У черзі вже 30 нагадувань"); return; }
  snprintf(path, sizeof(path), "/r%d.txt", reasonNext);
  File f = LittleFS.open(path, "w");
  bool ok = f && f.print(buf) == strlen(buf);
  if (f) f.close();
  if (!ok) { tgSend("⚠️ Не вийшло зберегти. Спробуй ще раз"); return; }
  portENTER_CRITICAL(&photoLock);
  reasonIds[reasonCount] = reasonNext;
  reasonCount = reasonCount + 1;
  portEXIT_CRITICAL(&photoLock);
  reasonNext++;
  prefs.putInt("rnext", reasonNext);
  reasonVersion = reasonVersion + 1;
  if (reasonCount == 1) tgSend("❤️ Маленьке сердечко вже на екрані");
  else if (reasonCount <= 6) { snprintf(reply, sizeof(reply), "❤️ Сердечок на екрані: %d", (int)reasonCount); tgSend(reply); }
  else {
    snprintf(reply, sizeof(reply), "❤️ Збережено. На екрані 6 сердечок, ще чекають: %d", reasonCount - 6);
    tgSend(reply);
  }
}

void listReasons() {
  if (reasonCount == 0) { tgSend("Нагадувань немає. Додати: /reason"); return; }
  String all = "Чекають на Аліску:\n";
  int n = 1;
  for (int k = 0; k < reasonCount; k++) {
    all += "\n" + String(n++) + ". " + loadReason(reasonIds[k]);
    if (all.length() > 3000) { tgSend(all.c_str()); all = String(); }     // Telegram has a limit for one message
  }
  all += "\n\nВидалити останнє: /reason_undo";
  tgSend(all.c_str());
}

// ---------- special days that Ihor adds from Telegram ----------
// They are saved in /days.txt, one line for each day: "8 3 text". They are stronger than the SPECIAL list
// at the top of this file. An empty text means "Ihor removed this day".
struct MyDay { int day, month; char text[80]; };
const int MAX_DAYS = 20, DAY_LETTERS = 34;
MyDay myDays[MAX_DAYS];
volatile int myDayCount = 0;
volatile bool daysChanged = false;    // Telegram task -> loop: "read the special days again"
int askedDay = 0;                     // 0 = nothing, 1 = waiting for a date, 2 = waiting for a text
int askDay = 0, askMonth = 0;         // the date Ihor is writing about

// "13.01", "13/1", "13 1" or "_13_01" -> day and month
bool readDate(String text, int& day, int& month) {
  text.replace("_", " ");
  text.trim();
  static const int LONG[] = {31, 29, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  if (sscanf(text.c_str(), "%d%*[./ -]%d", &day, &month) != 2) return false;
  return month >= 1 && month <= 12 && day >= 1 && day <= LONG[month - 1];
}

void saveDays() {
  File f = LittleFS.open("/days.txt", "w");
  if (!f) return;
  for (int k = 0; k < myDayCount; k++) f.printf("%d %d %s\n", myDays[k].day, myDays[k].month, myDays[k].text);
  f.close();
}

// add a day, or change its text. false = no more room
bool setDay(int day, int month, const char* text) {
  int k = 0;
  while (k < myDayCount && (myDays[k].day != day || myDays[k].month != month)) k++;
  if (k == MAX_DAYS) return false;
  portENTER_CRITICAL(&photoLock);                 // the other core reads this list
  myDays[k].day = day;
  myDays[k].month = month;
  strncpy(myDays[k].text, text, sizeof(myDays[k].text) - 1);
  myDays[k].text[sizeof(myDays[k].text) - 1] = 0;
  if (k == myDayCount) myDayCount = k + 1;
  portEXIT_CRITICAL(&photoLock);
  return true;
}

void loadDays() {
  if (!LittleFS.exists("/days.txt")) return;
  File f = LittleFS.open("/days.txt", "r");
  while (f.available()) {
    String line = f.readStringUntil('\n');
    int a = line.indexOf(' '), b = line.indexOf(' ', a + 1);
    if (a > 0 && b > 0) setDay(line.substring(0, a).toInt(), line.substring(a + 1, b).toInt(), line.substring(b + 1).c_str());
  }
  f.close();
}

// is this day in the list at the top of the file?
const char* builtInDay(int day, int month) {
  for (const Special& s : SPECIAL) if (s.day == day && s.month == month) return s.text;
  return nullptr;
}

// Ihor's own days. 1 = found (the text is in out), 0 = he removed this day, -1 = nothing about this day
int findMyDay(int day, int month, char* out, size_t size) {
  int found = -1;
  portENTER_CRITICAL(&photoLock);
  for (int k = 0; k < myDayCount; k++)
    if (myDays[k].day == day && myDays[k].month == month) { found = myDays[k].text[0] ? 1 : 0; strncpy(out, myDays[k].text, size - 1); out[size - 1] = 0; }
  portEXIT_CRITICAL(&photoLock);
  return found;
}

void askDate() {
  askedDay = 1;
  tgSend("📅 Який день? Напиши дату, наприклад: 05.06");
}

// Ihor's answer: first the date, then the text
void dayAnswer(const String& text) {
  char reply[300], old[80];
  if (askedDay == 1) {
    if (!readDate(text, askDay, askMonth)) { tgSend("Не розумію дату. Напиши день і місяць, наприклад: 05.06"); return; }
    askedDay = 2;
    int mine = findMyDay(askDay, askMonth, old, sizeof(old));
    if (mine < 0 && builtInDay(askDay, askMonth)) { snprintf(old, sizeof(old), "%s", builtInDay(askDay, askMonth)); mine = 1; }
    if (mine == 1) snprintf(reply, sizeof(reply), "Зараз %02d.%02d написано: «%s»\n\n✍️ Напиши новий текст (до %d символів)", askDay, askMonth, old, DAY_LETTERS);
    else snprintf(reply, sizeof(reply), "✍️ Що написати на екрані %02d.%02d? До %d символів, сердечко ❤ можна", askDay, askMonth, DAY_LETTERS);
    tgSend(reply);
    return;
  }
  static char buf[800];
  strncpy(buf, text.c_str(), sizeof(buf) - 1);
  buf[sizeof(buf) - 1] = 0;
  cleanText(buf);
  int letters = 0;
  for (char* c = buf; *c; c++) if ((*c & 0xC0) != 0x80) letters++;
  if (letters == 0 || letters > DAY_LETTERS) {
    snprintf(reply, sizeof(reply), "Потрібно від 1 до %d символів, а тут %d. Напиши ще раз", DAY_LETTERS, letters);
    tgSend(reply);
    return;
  }
  askedDay = 0;
  if (!setDay(askDay, askMonth, buf)) { tgSend("⚠️ Вже 20 днів. Спочатку видали якийсь: /special_days"); return; }
  saveDays();
  daysChanged = true;
  snprintf(reply, sizeof(reply), "✅ %02d.%02d: «%s»\n\nПодивитися: /day_%02d_%02d\nУсі дні: /special_days", askDay, askMonth, buf, askDay, askMonth);
  tgSend(reply);
}

void listDays() {
  String all = "📅 Особливі дні:\n";
  char line[200], text[80];
  for (int month = 1; month <= 12; month++)
    for (int day = 1; day <= 31; day++) {
      int mine = findMyDay(day, month, text, sizeof(text));
      const char* show = mine == 1 ? text : mine < 0 ? builtInDay(day, month) : nullptr;
      if (!show) continue;
      snprintf(line, sizeof(line), "\n%02d.%02d – %s\nвидалити: /remove_day_%02d_%02d\n", day, month, show, day, month);
      all += line;
      if (all.length() > 3000) { tgSend(all.c_str()); all = String(); }
    }
  all += "\nІ 22 число кожного місяця.\nДодати або змінити: /add_special_day";
  tgSend(all.c_str());
}

void removeDay(const String& date) {
  int day, month;
  char text[80];
  int mine = readDate(date, day, month) ? findMyDay(day, month, text, sizeof(text)) : 0;
  if (mine == 0 || (mine < 0 && !builtInDay(day, month))) { tgSend("Такого дня немає в списку: /special_days"); return; }
  if (!setDay(day, month, "")) { tgSend("⚠️ Не вийшло видалити"); return; }
  if (!builtInDay(day, month)) {                  // his own day: take it out of the list completely
    portENTER_CRITICAL(&photoLock);
    int k = 0;
    while (k < myDayCount && (myDays[k].day != day || myDays[k].month != month)) k++;
    for (; k + 1 < myDayCount; k++) myDays[k] = myDays[k + 1];
    myDayCount = myDayCount - 1;
    portEXIT_CRITICAL(&photoLock);
  }
  saveDays();
  daysChanged = true;
  tgSend("🗑 Видалено");
}

// /day 26.12: show another date for 5 minutes, to see how it will look
volatile long testShift = 0;          // how many seconds the shown date is ahead of the real one
volatile uint32_t testAt = 0;

void showDay(const String& text) {
  int day = 0, month = 0;
  if (!readDate(text, day, month)) {
    testShift = 0;
    tgSend("Показую справжню дату. Щоб побачити іншу, напиши, наприклад: /day 13.01");
    return;
  }
  time_t real = time(nullptr);
  struct tm t;
  localtime_r(&real, &t);
  if (month < t.tm_mon + 1 || (month == t.tm_mon + 1 && day < t.tm_mday)) t.tm_year++;   // already over: the next year
  t.tm_mday = day;
  t.tm_mon = month - 1;
  t.tm_isdst = -1;
  testShift = mktime(&t) - real;
  testAt = millis();
  char reply[120];
  snprintf(reply, sizeof(reply), "🔎 5 хвилин показую %02d.%02d.%d. Потім дата повернеться сама", t.tm_mday, t.tm_mon + 1, t.tm_year + 1900);
  tgSend(reply);
}

// ---------- countdown to the next meeting (/meet 02.01) ----------
volatile int meetDay = 0, meetMonth = 0, meetYear = 0;   // 0 = no countdown

// How many days from today until this date? 0 = today
long daysUntil(int day, int month) {
  // 1. what day is it today?
  time_t nowSec = time(nullptr) + testShift;
  struct tm today;
  localtime_r(&nowSec, &today);    // now "today" knows the year, month and day
  today.tm_hour = 12;
  today.tm_min = 0;
  today.tm_sec = 0;
  // 2. the date of the meeting
  struct tm meet = { };
  meet.tm_year = today.tm_year;    // the same year as today
  meet.tm_mon  = month - 1;        // tm_mon counts from 0
  meet.tm_mday = day;
  meet.tm_hour = 12;
  meet.tm_isdst = -1;
  // 3. turn both into seconds and subtract
  long a = mktime(&today);
  long b = mktime(&meet);
  long days = lround((b - a) / 3600.0 / 24);     // round: one day in March has only 23 hours
  // 4. already over this year? then it is next year
  if (days < 0) {
    meet.tm_year++;
    meet.tm_isdst = -1;
    b = mktime(&meet);
    days = lround((b - a) / 3600.0 / 24);
  }
  return days;
}

void saveMeet() {
  prefs.putInt("meetd", meetDay);
  prefs.putInt("meetm", meetMonth);
  prefs.putInt("meety", meetYear);
  daysChanged = true;
  reasonVersion = reasonVersion + 1;               // the small hearts may have to make room for the longer text
}

void removeMeet() {
  tgSend(meetDay ? "🗑 Відлік прибрано" : "Відліку немає. Додати: /meet 02.01");
  meetDay = 0;
  saveMeet();
}

void setMeet(const String& text) {
  char reply[220];
  int day = 0, month = 0;
  if (!readDate(text, day, month)) {
    tgSend(meetDay ? "Напиши дату зустрічі, наприклад: /meet 02.01\n\nПрибрати відлік: /remove_meet" : "Напиши дату зустрічі, наприклад: /meet 02.01");
    return;
  } else {
    long days = daysUntil(day, month);
    time_t t = time(nullptr) + testShift;
    struct tm d;
    localtime_r(&t, &d);
    meetYear = d.tm_year + 1900 + (month < d.tm_mon + 1 || (month == d.tm_mon + 1 && day < d.tm_mday) ? 1 : 0);
    meetMonth = month;
    meetDay = day;
    snprintf(reply, sizeof(reply), "💞 Зустріч %02d.%02d.%d. Днів залишилось: %ld\n\nПрибрати: /remove_meet", day, month, (int)meetYear, days);
    tgSend(reply);
  }
  saveMeet();
}

// commands for Ihor only
void command(const String& c) {
  askedReason = false;                        // another command: forget the unfinished questions
  askedDay = 0;
  if (c == "/gift") {
    prefs.putBool("intro", true);
    tgSend("🎁 Готово. Вимкни годинник: заставка зіграє один раз, коли його увімкнуть наступного разу і він знайде Wi-Fi");
  } else if (c == "/intro") {
    introNow = true;
    tgSend("🎬 Показую заставку");
  } else if (c == "/reason") {
    askedReason = true;
    tgSend("✍️ Напиши нагадування наступним повідомленням (до 180 символів)");
  } else if (c.startsWith("/reason ") || c.startsWith("/reason\n")) {
    addReason(c.substring(8));
  } else if (c == "/add_special_day" || c == "/write_text_to_day") {
    askDate();
  } else if (c == "/meet" || c.startsWith("/meet ")) {
    setMeet(c.substring(5));
  } else if (c == "/remove_meet") {
    removeMeet();
  } else if (c == "/special_days") {
    listDays();
  } else if (c.startsWith("/remove_day_")) {
    removeDay(c.substring(12));
  } else if (c.startsWith("/day")) {
    showDay(c.substring(4));
  } else if (c == "/reasons") {
    listReasons();
  } else if (c == "/reason_undo") {
    int last = reasonCount ? reasonIds[reasonCount - 1] : -1;
    if (last < 0) tgSend("Нагадувань немає");
    else if (reasonOn && last == reasonOpen) tgSend("Запізно, вона вже його відкрила 🙂");
    else { dropReason(last); tgSend("🗑 Видалено"); }
  } else if (c == "/photos" || c == "/remove") {
    listPhotos();
  } else if (c == "/remove_oldest") {
    int n = 0;
    while (photoCount > 0 && n < 5) { removePhoto(photoIds[0]); n++; }
    char done[80];
    snprintf(done, sizeof(done), "🗑 Видалено: %d. Залишилось фото: %d", n, (int)photoCount);
    tgSend(done);
  } else if (c == "/remove_all") {
    while (photoCount > 0) removePhoto(photoIds[0]);
    tgSend("🗑 Усі фото видалено");
  } else if (c.startsWith("/remove_")) {
    tgSend(removePhoto(c.substring(8).toInt()) ? "🗑 Видалено" : "Такого фото вже немає");
  } else {
    static char reply[1100];
    snprintf(reply, sizeof(reply), "Просто напиши текст або надішли фото.\n\n/reason – маленьке нагадування\n/reasons – які ще чекають\n/add_special_day – додати особливий день\n/write_text_to_day – змінити текст дня\n/special_days – усі особливі дні\n/gift – підготувати як подарунок\n"
             "/intro – показати заставку зараз\n/day 13.01 – показати інший день на 5 хвилин\n/meet 02.01 – відлік до зустрічі\n/photos – усі фото, і як їх видалити\n\nФото: %d", (int)photoCount);
    tgSend(reply);
  }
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
  answer = String();
  bool got = false;
  for (JsonObject u : doc["result"].as<JsonArray>()) {
    got = true;
    offset = u["update_id"].as<int64_t>() + 1;
    JsonObject m = u["message"];
    bool mine = m["from"]["id"].as<int64_t>() == atoll(MY_CHAT_ID)      // written by Ihor
             && m["chat"]["id"].as<int64_t>() == atoll(MY_CHAT_ID);     // in his private chat with the bot
    String text = m["text"] | "", caption = m["caption"] | "", group = m["media_group_id"] | "", photo;
    for (JsonObject ph : m["photo"].as<JsonArray>()) {          // the same photo in several sizes:
      int w = ph["width"] | 0, h = ph["height"] | 0;            // take the biggest that fits our screen
      if (!photo.length() || (w <= 320 && h <= 320)) photo = ph["file_id"] | "";
    }
    Serial.printf("message received, from Ihor: %s\n", mine ? "yes" : "NO");
    if (!mine) continue;                                        // only Ihor can write
    doc.clear();                                                // free the memory before the next request
    if (photo.length()) takePhoto(photo, caption, group);
    else if (text[0] == '/') command(text);
    else if (text.length() && askedDay) dayAnswer(text);
    else if (text.length() && askedReason) { askedReason = false; addReason(text); }
    else if (text.length()) { deliver(text); tgSend("💌 Доставлено на годинник"); }
    else tgSend("Я розумію тільки текст і фото 🙂");
    break;                                                      // we ask for one message at a time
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
  bool menuSent = false;
  for (;;) {
    bool more = false;
    if (WiFi.status() == WL_CONNECTED) {
      if (tzChoice == "auto" && (int32_t)(millis() - zoneAt) >= 0)
        zoneAt = millis() + (detectTimezone() ? 6 * 3600000UL : 60000UL);   // every 6 hours; after a failure, in 1 min
      if (readNotify && tgSend("👀 Аліска прочитала твоє повідомлення")) readNotify = false;
      if (sendHeart && tgSend("Аліска думає про тебе ❤️")) sendHeart = false;
      if (sendLove && tgSend("Аліска надіслала тобі сердечко ❤️")) sendLove = false;
      if (reasonRead && tgSend("Аліска прочитала твоє маленьке нагадування ❤️")) reasonRead = false;
      if (!menuSent) menuSent = sendMenu();
      more = tgCheckMessages();
    }
    if (millis() - lastReport > 60000) {   // once a minute: how is the memory doing?
      lastReport = millis();
      uint32_t freeMem = heap_caps_get_free_size(MALLOC_CAP_8BIT);
      Serial.printf("free memory %u, biggest block %u\n", (unsigned)freeMem,
                    (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
      Serial.printf("heart: %u us for a picture, %u pictures in a minute. never used: %u bytes of this stack, %u of the loop's\n",
                    (unsigned)heartUs, (unsigned)heartCount, (unsigned)uxTaskGetStackHighWaterMark(nullptr),
                    (unsigned)uxTaskGetStackHighWaterMark(clockTask));
      heartCount = 0;
      static int low = 0;                  // safety net: a fresh start beats a frozen clock. Twice in a row,
      low = freeMem < 20000 ? low + 1 : 0; // because painting a photo also needs memory for a moment
      if (low > 1) ESP.restart();
    }
    vTaskDelay(pdMS_TO_TICKS(more ? 100 : 2000));   // ask Telegram every 2 seconds
  }
}

// ---------- messages waiting to be read ----------
// Each message is a file, /m0.txt, /m1.txt..., so many of them fit and they survive power cuts.
const int MAXQ = 40;              // at most 40 unread messages; after that the oldest one goes
int32_t msgIds[MAXQ];             // their numbers, from the oldest to the newest
int msgNext = 0;                  // the number for the next new one
int qCount = 0, qPos = 0;         // how many there are, and which one she is reading
String pageLine[4];               // the text on the card right now
int pageLines = 0, pageStart = 0, pageNext = 0;
bool hasNext = false;             // the button says "Next" instead of "Close"
char countStr[12] = "";           // "1/2"
int pageLen = 0;                  // length of the whole message
int pagePhoto = -1;               // the photo that came with this message (-1 = none)
bool loveSent = false;            // she pressed the heart button on this card

void saveQueue() {                // remember the list
  prefs.putBytes("mids", msgIds, sizeof(msgIds));
  prefs.putInt("mcount", qCount);
  prefs.putInt("mnext", msgNext);
}

String loadMsg(int k) {
  char path[16];
  snprintf(path, sizeof(path), "/m%d.txt", (int)msgIds[k]);
  if (!LittleFS.exists(path)) return String();
  File f = LittleFS.open(path, "r");
  String text = f.readString();
  f.close();
  return text;
}

void storeMsg(int k, const String& text) {
  char path[16];
  snprintf(path, sizeof(path), "/m%d.txt", (int)msgIds[k]);
  File f = LittleFS.open(path, "w");
  if (f) { f.print(text); f.close(); }
}

void dropFirst(int n) {           // forget the n oldest messages
  for (int k = 0; k < n && k < qCount; k++) {
    char path[16];
    snprintf(path, sizeof(path), "/m%d.txt", (int)msgIds[k]);
    if (LittleFS.exists(path)) LittleFS.remove(path);
  }
  for (int k = n; k < qCount; k++) msgIds[k - n] = msgIds[k];
  qCount -= n;
}

void addMsg(const String& text) {
  msgIds[qCount] = msgNext++;
  storeMsg(qCount, text);
  qCount++;
}

void loadQueue() {
  if (prefs.isKey("mcount")) {
    prefs.getBytes("mids", msgIds, sizeof(msgIds));
    qCount = prefs.getInt("mcount", 0);
    msgNext = prefs.getInt("mnext", 0);
    return;
  }
  char key[4];                    // messages from the previous version of this program
  int n = prefs.getInt("qn", 0);
  for (int k = 0; k < 8; k++) {
    snprintf(key, sizeof(key), "q%d", k);
    if (k < n) addMsg(prefs.getString(key, ""));
    if (prefs.isKey(key)) prefs.remove(key);
  }
  saveQueue();
}

// how many photos does this message bring? 0 = it has its own text or no photo
int photosIn(const String& text) {
  if (text[0] != PHOTO_MARK) return 0;
  int comma = text.indexOf(','), end = text.indexOf(PHOTO_END);
  return comma > 0 && comma < end ? text.substring(comma + 1, end).toInt() : 0;
}

// fill the card: up to 4 lines, word by word, starting at pageStart
void loadPage() {
  const int W = 268;
  String text = loadMsg(qPos);
  pagePhoto = -1;
  if (text[0] == PHOTO_MARK) {              // mark, number, end, text
    int end = text.indexOf(PHOTO_END);
    if (end > 0) pagePhoto = text.substring(1, end).toInt();
    text = text.substring(end > 0 ? end + 1 : 2);
  }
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
  pageLen = len;
  hasNext = pageNext < len || qPos + 1 < qCount;
  if (qCount > 1) snprintf(countStr, sizeof(countStr), "%d/%d", qPos + 1, qCount);
  else countStr[0] = 0;
}

// ---------- drawing ----------
char timeStr[6] = "", dateStr[80] = "", daysStr[48] = "", meetStr[64] = "";
float openE = 0;                  // 0 = clock screen, 1 = message open, in between = moving

float lerpf(float a, float b, float t) { return a + (b - a) * t; }
float clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
uint16_t rgb(const uint8_t c[3]) { return tft.color565(c[0], c[1], c[2]); }
uint16_t blend(const uint8_t a[3], const uint8_t b[3], float t) {
  return tft.color565(mix(a[0], b[0], t), mix(a[1], b[1], t), mix(a[2], b[2], t));
}
const uint8_t WHITE_C[3] = {255, 255, 255};

// a flat heart: two circles and a triangle that touches them. r = radius of the circles
void flatHeart(LGFX_Sprite& g, int cx, int cy, int r, uint16_t c) {
  float a = 0.88f * r, h = 2.1f * r, len = sqrtf(a * a + h * h);
  float dir = atan2f(-h, a) + asinf(r / len), side = sqrtf(len * len - r * r);
  int px = roundf(side * cosf(dir)), py = roundf(h + side * sinf(dir)), tip = cy + roundf(h);
  g.fillSmoothCircle(cx - (int)roundf(a), cy, r, c);
  g.fillSmoothCircle(cx + (int)roundf(a), cy, r, c);
  g.fillTriangle(cx - px, cy + py, cx + px, cy + py, cx, tip, c);
  g.fillTriangle(cx - px, cy + py, cx + px, cy + py, cx, cy, c);
  g.drawWideLine(cx - px, cy + py, cx, tip, 0.6f, c);
  g.drawWideLine(cx + px, cy + py, cx, tip, 0.6f, c);
}

// the small hearts with reminders. There are 8 free places: 4 on the left and 4 on the right of the big heart
const int MINIS = 6;
int miniId[MINIS] = {-1, -1, -1, -1, -1, -1};     // which reminder this heart brings, -1 = no heart
int miniX[MINIS], miniY[MINIS], miniPlace[MINIS];
const uint8_t MINI_C[3] = {255, 72, 104};

// compare the hearts with the list: remove old ones, add new ones in random free places. true = something changed
bool updateMinis() {
  static uint32_t seen = 0;
  if (seen == reasonVersion) return false;
  seen = reasonVersion;
  int32_t ids[MAX_REASONS];
  portENTER_CRITICAL(&photoLock);
  int n = reasonCount;
  memcpy(ids, reasonIds, sizeof(ids));
  portEXIT_CRITICAL(&photoLock);

  uint8_t taken = 0;                                             // one bit for each place
  for (int m = 0; m < MINIS; m++) {
    bool alive = false;
    for (int k = 0; k < n; k++) if (ids[k] == miniId[m]) alive = true;
    if (meetDay && miniPlace[m] % 4 == 3) alive = false;         // the bottom places are for the countdown text
    if (!alive) miniId[m] = -1;
    else taken |= 1 << miniPlace[m];
  }
  for (int k = 0; k < n; k++) {
    int empty = -1;
    bool shown = false;
    for (int m = 0; m < MINIS; m++) { if (miniId[m] == ids[k]) shown = true; if (miniId[m] < 0) empty = m; }
    if (shown) continue;
    if (empty < 0) break;                                        // 6 hearts already: the others wait
    int place;
    do place = random(0, 8); while ((taken >> place & 1) || (meetDay && place % 4 == 3));
    taken |= 1 << place;
    static const int ROW[4] = {64, 108, 152, 215};
    miniId[empty] = ids[k];
    miniPlace[empty] = place;
    miniX[empty] = place < 4 ? random(28, 70) : random(252, 293);
    miniY[empty] = ROW[place % 4] + (place % 4 < 3 ? random(-3, 4) : 0);
  }
  return true;
}

void drawMini(LGFX_Sprite& g, int m, int x, int y) {
  y += roundf(4 * sinf(millis() * 0.0026f + m * 1.7f));          // each one floats in its own rhythm
  flatHeart(g, x, y, 9, rgb(MINI_C));
  g.fillSmoothCircle(x - 10, y - 3, 2, TFT_WHITE);
}

void drawMinisOnly() {
  static LGFX_Sprite box(&tft);
  for (int m = 0; m < MINIS; m++) {
    if (miniId[m] < 0) continue;
    if (!box.getBuffer()) { box.setColorDepth(16); if (!box.createSprite(46, 38)) return; }
    box.fillSprite(rgb(bgC));
    drawMini(box, m, 23, 14);
    box.pushSprite(miniX[m] - 23, miniY[m] - 14);
    tft.waitDMA();
  }
}

// which small heart is under the finger? -1 = none
int miniAt(int x, int y) {
  int best = -1, bestDist = 36 * 36;
  for (int m = 0; m < MINIS; m++) {
    if (miniId[m] < 0) continue;
    int dx = x - miniX[m], dy = y - miniY[m] - 5, dist = dx * dx + dy * dy;
    if (dist < bestDist) { bestDist = dist; best = m; }
  }
  return best;
}

float uiA = 1;                    // 0 = texts invisible, 1 = visible (the opening fades them in)

// ---------- falling hearts ----------
const int DROPS = 22;
float dropX[DROPS], dropY[DROPS], dropV[DROPS], dropS[DROPS];   // place, speed, size
uint32_t rainUntil = 0;           // new hearts keep falling until then
bool raining = false;

void startRain(int seconds) {
  if (!raining)
    for (int k = 0; k < DROPS; k++) {
      dropX[k] = random(5, 315); dropY[k] = -10 - random(0, 260);
      dropV[k] = random(55, 120); dropS[k] = random(4, 9);
    }
  raining = true;
  rainUntil = millis() + seconds * 1000;
}

void moveRain(float dt) {
  if (!raining) return;
  if (dt > 0.1f) dt = 0.1f;
  bool any = false, more = (int32_t)(rainUntil - millis()) > 0;
  for (int k = 0; k < DROPS; k++) {
    dropY[k] += dropV[k] * dt;
    if (dropY[k] > 255 && more) { dropY[k] = -12; dropX[k] = random(5, 315); }   // back to the top
    if (dropY[k] <= 255 && (more || dropY[k] > -12)) any = true;
    else if (!more) dropY[k] = 300;                                              // finished
  }
  raining = any || more;
}

void drawRain(int top) {
  if (!raining) return;
  for (int k = 0; k < DROPS; k++) {
    float r = dropS[k] * 0.5f, y = dropY[k] - top, x = dropX[k] + 5 * sinf(dropY[k] * 0.03f + k);
    if (y < -12 || y > STRIP_H + 12) continue;
    uint16_t c = blend(topC, botC, (k % 4) * 0.2f);
    int ir = r + 0.5f, ix = x, iy = y;
    strip.fillSmoothCircle(ix - ir, iy, ir, c);                  // two circles and a triangle = a heart
    strip.fillSmoothCircle(ix + ir, iy, ir, c);
    strip.fillTriangle(ix - 2 * ir, iy + ir / 2, ix + 2 * ir, iy + ir / 2, ix, iy + 3 * ir, c);
  }
}

// ---------- settings: she swipes down to open them ----------
const int P_TILES = 0, P_TIMER = 1, P_WATCH = 2, P_LIGHT = 3, P_WIFI = 4;
int setPage = P_TILES;
bool setOpen = false;             // open (or opening)
float setE = 0;                   // 0 = hidden above the screen, 1 = covers the whole screen
bool timerRun = false, watchRun = false, alertOn = false, wifiSure = false;
int timerSet = 5 * 60;            // the timer is set to this many seconds
int timerUnit = 1;                // what + and - change: 0 = hours, 1 = minutes, 2 = seconds
int32_t timerLeft = 5 * 60000;    // milliseconds left while it is paused
uint32_t timerDue = 0, watchStart = 0, watchSum = 0;
int dayLight = 200;               // screen brightness right now
int lightUser = 0;                // 0 = automatic, otherwise the brightness she chose
bool fingerDown = false;          // for the buttons: is a finger on the screen, and where did it land?
int32_t fingerX = 0, fingerY = 0;

int32_t timerNow() {
  if (!timerRun) return timerLeft;
  int32_t left = timerDue - millis();
  return left > 0 ? left : 0;
}
uint32_t watchNow() { return watchSum + (watchRun ? millis() - watchStart : 0); }

// milliseconds -> "04:59", or "1:04:59" from one hour
void minSec(uint32_t ms, char* out, size_t size) {
  unsigned s = ms / 1000;
  if (s >= 3600) snprintf(out, size, "%u:%02u:%02u", s / 3600, s / 60 % 60, s % 60);
  else snprintf(out, size, "%02u:%02u", s / 60, s % 60);
}

// Is the finger inside this rectangle?
bool inside(int x, int y, int w, int h) { return fingerX >= x && fingerX < x + w && fingerY >= y && fingerY < y + h; }

// Warsaw's difference from UTC in seconds: summer time is from the last Sunday of March to the last one of October
long warsawOffset() {
  time_t t = time(nullptr);
  struct tm g;
  gmtime_r(&t, &g);
  int month = g.tm_mon + 1;
  bool summer = month > 3 && month < 10;
  if (month == 3 || month == 10) {
    int lastSunday = 31 - (g.tm_wday + 31 - g.tm_mday) % 7;
    bool after = g.tm_mday > lastSunday || (g.tm_mday == lastSunday && g.tm_hour >= 1);
    summer = month == 3 ? after : !after;
  }
  return summer ? 7200 : 3600;
}

// the other city: in Lviv she sees Warsaw, in Warsaw she sees Lviv
void otherCity(const char*& name, char* out, size_t size) {
  long offset = warsawOffset();
  name = "Варшава";
  if (clockOffset() == offset) { name = "Львів"; offset += 3600; }
  time_t t = time(nullptr) + offset;
  struct tm c;
  gmtime_r(&t, &c);
  strftime(out, size, "%H:%M", &c);
}

// small pictures, about 28x28, around the point (x, y). bg = the colour behind them
void icon(int kind, int x, int y, uint16_t c, uint16_t bg) {
  switch (kind) {
    case 0:                                                      // photos: a frame with a sun and mountains
      strip.fillSmoothRoundRect(x - 14, y - 11, 28, 22, 4, c);
      strip.fillSmoothRoundRect(x - 12, y - 9, 24, 18, 3, bg);
      strip.fillSmoothCircle(x - 6, y - 4, 2, c);
      strip.fillTriangle(x - 10, y + 7, x - 4, y, x + 2, y + 7, c);
      strip.fillTriangle(x - 3, y + 7, x + 4, y - 4, x + 11, y + 7, c);
      break;
    case 1:                                                      // timer: hourglass
      strip.drawWideLine(x - 8, y - 12, x + 8, y - 12, 1.2f, c);
      strip.drawWideLine(x - 8, y + 12, x + 8, y + 12, 1.2f, c);
      strip.fillTriangle(x - 7, y - 10, x + 7, y - 10, x, y, c);
      strip.fillTriangle(x - 7, y + 10, x + 7, y + 10, x, y, c);
      break;
    case 2:                                                      // stopwatch
      strip.drawWideLine(x - 3, y - 13, x + 3, y - 13, 1.2f, c);
      strip.drawWideLine(x, y - 13, x, y - 9, 1.2f, c);
      strip.fillSmoothCircle(x, y + 2, 11, c);
      strip.fillSmoothCircle(x, y + 2, 9, bg);
      strip.drawWideLine(x, y + 2, x, y - 4, 1.0f, c);
      break;
    case 3:                                                      // brightness: sun
      strip.fillSmoothCircle(x, y, 6, c);
      for (int k = 0; k < 8; k++) {
        float a = k * PI / 4;
        strip.drawWideLine(x + 9.5f * cosf(a), y + 9.5f * sinf(a), x + 13 * cosf(a), y + 13 * sinf(a), 1.0f, c);
      }
      break;
    case 4:                                                      // the other city: globe
      strip.fillSmoothCircle(x, y, 12, c);
      strip.fillSmoothCircle(x, y, 10, bg);
      strip.drawEllipse(x, y, 5, 11, c);
      strip.drawFastVLine(x, y - 11, 22, c);
      strip.drawFastHLine(x - 11, y, 22, c);
      strip.drawFastHLine(x - 9, y - 5, 19, c);
      strip.drawFastHLine(x - 9, y + 5, 19, c);
      break;
    case 5:                                                      // Wi-Fi
      for (int r = 17; r >= 7; r -= 5) strip.fillArc(x, y + 9, r, r - 2, 225, 315, c);
      strip.fillSmoothCircle(x, y + 8, 2, c);
      break;
  }
}

void label(const char* text, int x, int y, uint16_t c) {
  strip.setTextColor(c);
  strip.drawString(text, x, y);
}

// strong = the main button of the page. A button gets lighter while the finger is on it
void button(const char* text, int x, int y, int w, int h, bool strong, int oy) {
  bool press = fingerDown && inside(x, y, w, h);
  strip.fillSmoothRoundRect(x, y + oy, w, h, 16, blend(strong ? topC : btnC, WHITE_C, press ? 0.35f : 0));
  label(text, x + w / 2, y + h / 2 + oy, strong ? rgb(bgC) : TFT_WHITE);
}

// big digits, each in its own place, so that they don't jump from side to side
void bigDigits(const char* text, int cx, int y, int digit, int colon) {
  float width = 0;
  for (const char* p = text; *p; p++) width += *p == ':' || *p == '.' ? colon : digit;
  float x = cx - width / 2;
  strip.setFont(&fonts::Orbitron_Light_32);
  strip.setTextSize(1);
  strip.setTextColor(TFT_WHITE);
  for (const char* p = text; *p; p++) {
    float w = *p == ':' || *p == '.' ? colon : digit;
    char one[2] = {*p, 0};
    strip.drawString(one, x + w / 2, y);
    x += w;
  }
  strip.setFont(&ukFont);
  strip.setTextSize(1);
}

// oy = where the top of the settings is, seen from this strip
void drawSettings(int oy) {
  uint16_t bg = rgb(bgC), card = rgb(cardC), white = TFT_WHITE, soft = blend(topC, WHITE_C, 0.3f);
  char t[40];
  strip.fillRect(0, oy, 320, 240, bg);
  strip.setFont(&ukFont);
  strip.setTextSize(1);
  strip.setTextDatum(middle_center);

  if (setPage == P_TILES) {
    label("Налаштування", 160, 15 + oy, white);
    strip.drawWideLine(293, 9 + oy, 304, 20 + oy, 1.2f, soft);   // the x
    strip.drawWideLine(304, 9 + oy, 293, 20 + oy, 1.2f, soft);
    const char* city;
    char cityTime[8];
    otherCity(city, cityTime, sizeof(cityTime));
    const char* names[6] = {"Фото", "Таймер", "Секундомір", "Яскравість", city, "Wi-Fi"};
    for (int k = 0; k < 6; k++) {
      int x = 6 + k % 3 * 104, y = 32 + k / 3 * 98;
      if (y + oy > STRIP_H || y + 90 + oy < 0) continue;         // not in this strip
      bool on = (k == 1 && timerRun) || (k == 2 && watchRun);    // working right now
      bool press = fingerDown && inside(x, y, 100, 90);
      uint16_t back = blend(on ? topC : cardC, WHITE_C, press ? 0.25f : 0);
      strip.fillSmoothRoundRect(x, y + oy, 100, 90, 16, back);
      icon(k, x + 50, y + 24 + oy, on ? bg : soft, back);
      strip.setFont(&smallFont);
      label(names[k], x + 50, y + 54 + oy, on ? bg : white);
      strip.setFont(&ukFont);
      if (k == 0) snprintf(t, sizeof(t), photoCount ? "%d" : "ще немає", (int)photoCount);
      if (k == 1) minSec(timerNow() + 999, t, sizeof(t));
      if (k == 2) minSec(watchNow(), t, sizeof(t));
      if (k == 3) { if (lightUser) snprintf(t, sizeof(t), "%d%%", lightUser * 100 / 255); else snprintf(t, sizeof(t), "Авто"); }
      if (k == 4) snprintf(t, sizeof(t), "%s", cityTime);
      if (k == 5) snprintf(t, sizeof(t), "%s", WiFi.status() == WL_CONNECTED ? "Є зв'язок" : "Немає");
      label(t, x + 50, y + 75 + oy, on ? bg : soft);
    }
  } else {
    if (!alertOn) {
      strip.drawWideLine(16, 20 + oy, 9, 27 + oy, 1.4f, soft);     // back
      strip.drawWideLine(9, 27 + oy, 16, 34 + oy, 1.4f, soft);
      label("Назад", 51, 27 + oy, soft);
    }
    const char* titles[] = {"", "Таймер", "Секундомір", "Яскравість", "Wi-Fi"};
    label(alertOn ? "Час вийшов!" : titles[setPage], 170, 27 + oy, white);
  }

  if (setPage == P_TIMER) {
    unsigned sec = (timerNow() + 999) / 1000;
    snprintf(t, sizeof(t), "%02u:%02u:%02u", sec / 3600, sec / 60 % 60, sec % 60);
    if (!alertOn) {                                              // the part that + and - change
      strip.fillSmoothRoundRect(70 + timerUnit * 64, 74 + oy, 52, 58, 14, card);
      const char* units[] = {"год", "хв", "сек"};
      label(units[timerUnit], 96 + timerUnit * 64, 146 + oy, soft);
    }
    bigDigits(t, 160, 103 + oy, 26, 12);
    if (alertOn) button("Добре", 10, 168, 300, 56, true, oy);
    else {
      button("", 8, 74, 56, 58, false, oy);
      button("", 256, 74, 56, 58, false, oy);
      strip.drawWideLine(27, 103 + oy, 45, 103 + oy, 1.6f, white);     // -
      strip.drawWideLine(275, 103 + oy, 293, 103 + oy, 1.6f, white);   // +
      strip.drawWideLine(284, 94 + oy, 284, 112 + oy, 1.6f, white);
      button(timerRun ? "Пауза" : "Старт", 10, 168, 145, 56, true, oy);
      button("Скинути", 165, 168, 145, 56, false, oy);
    }
  }
  if (setPage == P_WATCH) {
    uint32_t ms = watchNow();
    snprintf(t, sizeof(t), "%02u:%02u:%02u.%u", (unsigned)(ms / 3600000), (unsigned)(ms / 60000 % 60),
             (unsigned)(ms / 1000 % 60), (unsigned)(ms / 100 % 10));
    bigDigits(t, 160, 103 + oy, 29, 13);
    button(watchRun ? "Стоп" : "Старт", 10, 168, 145, 56, true, oy);
    button("Скинути", 165, 168, 145, 56, false, oy);
  }
  if (setPage == P_LIGHT) {
    int w = 60 + (dayLight - 20) * 228 / 235;
    strip.fillSmoothRoundRect(16, 64 + oy, 288, 62, 18, card);
    strip.fillSmoothRoundRect(16, 64 + oy, w < 60 ? 60 : w, 62, 18, rgb(topC));
    icon(3, 44, 95 + oy, bg, rgb(topC));
    snprintf(t, sizeof(t), "%d%%", dayLight * 100 / 255);
    label(t, 160, 146 + oy, white);
    button("Авто: вночі темніше", 10, 168, 300, 56, lightUser == 0, oy);
  }
  if (setPage == P_WIFI) {
    bool online = WiFi.status() == WL_CONNECTED;
    snprintf(t, sizeof(t), "%s", online ? WiFi.SSID().c_str() : "Немає зв'язку");
    label(t, 160, 78 + oy, white);
    int power = WiFi.RSSI();
    label(!online ? "Пробую ще раз..." : power > -60 ? "Сильний сигнал" : power > -75 ? "Добрий сигнал" : "Слабкий сигнал", 160, 104 + oy, soft);
    label(wifiSure ? "Я перезапущусь, візьми телефон" : "", 160, 142 + oy, white);
    button(wifiSure ? "Так, змінити" : "Змінити Wi-Fi", 10, 168, 300, 56, wifiSure, oy);
  }
  strip.fillSmoothRoundRect(136, 232 + oy, 48, 4, 2, soft);      // pull here to close
}

bool meetToday = false;           // today is the day of the meeting
bool showMeet = false;            // the bottom line shows the countdown now, not the days together

// draw the part of the screen that starts at row "top"
void drawStrip(int top) {
  if (setE >= 1) {                                    // only the settings are visible
    drawSettings(-top);
    if (alertOn) drawRain(top);
    strip.pushSprite(0, top);
    tft.waitDMA();
    return;
  }
  float e = openE;
  uint16_t bg = rgb(bgC);
  strip.fillSprite(bg);
  if (e < 0.5f) drawRain(top);                        // behind everything

  float a = clamp01(1 - e * 3) * uiA;                       // date and counter fade out first
  if (a > 0) {
    strip.setFont(&ukFont);
    strip.setTextSize(1);
    strip.setTextDatum(middle_center);
    strip.setTextColor(blend(bgC, WHITE_C, a));
    if (strip.textWidth(dateStr) > 310) strip.setFont(&smallFont);   // a long text: the smaller font
    strip.drawString(dateStr, 160, 190 - top);
    strip.setFont(&ukFont);
    strip.drawString(showMeet && meetStr[0] ? meetStr : daysStr, 160, 213 - top);
  }

  if (e < 0.2f && uiA >= 1)
    for (int m = 0; m < MINIS; m++)
      if (miniId[m] >= 0 && miniY[m] + 24 >= top && miniY[m] - 14 < top + STRIP_H) drawMini(strip, m, miniX[m], miniY[m] - top);
  if (e < 0.2f && uiA >= 1) {
    strip.fillSmoothRoundRect(136, 3 - top, 48, 4, 2, blend(bgC, WHITE_C, 0.35f));   // pull down here
    if (timerRun || watchRun) {                       // the timer or the stopwatch is working: a small label
      char t[12];
      minSec(timerRun ? timerNow() + 999 : watchNow(), t, sizeof(t));
      strip.setFont(&ukFont);
      strip.setTextSize(1);
      int w = strip.textWidth(t) + 18;                // wider when there are hours
      strip.fillSmoothRoundRect(8, 14 - top, w, 28, 14, rgb(cardC));
      strip.setTextColor(TFT_WHITE);
      strip.drawString(t, 8 + w / 2, 28 - top);
    }
  }

  if ((qCount > 0 && uiA >= 1) || e > 0) {                          // small bubble that grows into the card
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
      strip.drawString("Від Ігоря", 26, 72 - top);
      for (int k = 0; k < pageLines; k++)
        strip.drawString(pageLine[k].c_str(), 26, 97 + (4 - pageLines) * 12 + k * 24 - top);
      strip.setTextDatum(middle_right);
      strip.drawString(countStr, 294, 72 - top);
      strip.setTextDatum(middle_center);
      if (pageNext < pageLen || pagePhoto >= 0 || hasNext) {      // one wide button
        strip.fillSmoothRoundRect(24, 186 - top, 272, 38, 16, blend(cardC, btnC, b));
        strip.setTextColor(blend(btnC, WHITE_C, b));
        strip.drawString(pageNext < pageLen ? "Далі" : pagePhoto >= 0 ? "Подивитись фото" : "Далі", 160, 205 - top);
      } else {                                                    // the last page: Close and a heart for Ihor
        strip.fillSmoothRoundRect(24, 186 - top, 130, 38, 16, blend(cardC, btnC, b));
        strip.fillSmoothRoundRect(166, 186 - top, 130, 38, 16, blend(cardC, loveSent ? cardC : topC, b));
        uint16_t c = blend(btnC, WHITE_C, b);
        strip.setTextColor(c);
        strip.drawString("Закрити", 101, 205 - top);
        strip.drawWideLine(42, 200 - top, 52, 210 - top, 1, c);   // the x next to "Закрити"
        strip.drawWideLine(52, 200 - top, 42, 210 - top, 1, c);
        strip.setTextColor(blend(cardC, loveSent ? WHITE_C : bgC, b));
        strip.drawString(loveSent ? "Надіслано ❤" : "Надіслати ❤", 231, 205 - top);
      }
    }
  }

  strip.setTextDatum(middle_center);                  // the time flies to the top right corner
  strip.setTextColor(blend(bgC, WHITE_C, uiA));
  if (e >= 1) { strip.setFont(&fonts::Orbitron_Light_24); strip.setTextSize(1); }
  else        { strip.setFont(&fonts::Orbitron_Light_32); strip.setTextSize(lerpf(1.0f, 0.75f, e)); }
  strip.drawString(timeStr, lerpf(160, 262, e), lerpf(150, 28, e) - top);
  strip.setTextSize(1);

  heart.pushSprite(&strip, (int)lerpf(160, 35, e) - HW / 2, (int)lerpf(66, 28, e) - HH / 2 - top, bg);
  if (e >= 0.5f) drawRain(top);                       // in front of the card
  if (setE > 0) drawSettings((int)((setE - 1) * 240) - top);     // the settings slide over everything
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

// Ukrainian endings: 1 день, 2 дні, 5 днів, 11 днів, 21 день
const char* plural(long n, const char* one, const char* few, const char* many) {
  if (n % 10 == 1 && n % 100 != 11) return one;
  if (n % 10 >= 2 && n % 10 <= 4 && (n % 100 < 12 || n % 100 > 14)) return few;
  return many;
}

bool specialToday = false;
long daysTogether = 0;

// text for a special day, or false on a normal day
bool specialText(struct tm& now, char* out, size_t size) {
  int day = now.tm_mday, month = now.tm_mon + 1;
  char text[80];
  int mine = findMyDay(day, month, text, sizeof(text));          // Ihor's own days first
  if (mine == 0) return false;
  if (mine < 0 && builtInDay(day, month)) { snprintf(text, sizeof(text), "%s", builtInDay(day, month)); mine = 1; }
  if (mine == 1) { snprintf(out, size, "%s", text); return true; }
  int months = (now.tm_year + 1900 - 2026) * 12 + month - 8;     // since 22 August 2026
  if (day != 22 || months <= 0) return false;
  if (months % 12 == 0) snprintf(out, size, "%d %s разом ❤", months / 12, plural(months / 12, "рік", "роки", "років"));
  else snprintf(out, size, "%d %s разом ❤", months, plural(months, "місяць", "місяці", "місяців"));
  return true;
}

void updateTexts(struct tm& now) {
  strftime(timeStr, sizeof(timeStr), "%H:%M", &now);
  static const char* const WEEK[] = {"Нд", "Пн", "Вт", "Ср", "Чт", "Пт", "Сб"};
  snprintf(dateStr, sizeof(dateStr), "%s, %02d.%02d.%d", WEEK[now.tm_wday], now.tm_mday, now.tm_mon + 1, now.tm_year + 1900);

  time_t nowSec = time(nullptr) + testShift;
  struct tm start = { };
  start.tm_year = 126;
  start.tm_mon = 7;
  start.tm_mday = 22;
  start.tm_isdst = -1;
  long ddate  = mktime(&start);
  long passedDays = (nowSec - ddate) / 3600 / 24;
  daysTogether = passedDays;
  snprintf(daysStr, sizeof(daysStr), "%ld %s разом", passedDays, plural(passedDays, "день", "дні", "днів"));
  specialToday = specialText(now, dateStr, sizeof(dateStr));     // on a special day it replaces the date

  meetStr[0] = 0;
  meetToday = false;
  int today = (now.tm_year + 1900) * 10000 + (now.tm_mon + 1) * 100 + now.tm_mday;        // 20261224
  if (meetDay && today <= meetYear * 10000 + meetMonth * 100 + meetDay) {                 // not over yet
    long n = daysUntil(meetDay, meetMonth);
    if (n == 0) { snprintf(meetStr, sizeof(meetStr), "Сьогодні зустріч ❤"); specialToday = meetToday = true; }
    else if (n == 1) snprintf(meetStr, sizeof(meetStr), "Завтра зустріч ❤");
    else snprintf(meetStr, sizeof(meetStr), "%ld %s до зустрічі ❤", n, plural(n, "день", "дні", "днів"));
  }
}

// ---------- the opening ----------
float easeInOut(float t) { return t < 0.5f ? 4 * t * t * t : 1 - powf(2 - 2 * t, 3) / 2; }

// one page on a black screen: a picture and up to two lines. a = 0 invisible ... 1 bright
void introPage(const char* line1, const char* line2, int emoji, float a) {
  uint8_t g = 255 * a;
  int k32 = a * 32, rise = (1 - a) * 14;                         // comes up a little while it appears
  int y1 = emoji >= 0 ? (line2[0] ? 142 : 156) : (line2[0] ? 104 : 120);
  uint16_t* buf = (uint16_t*)strip.getBuffer();
  uint16_t colour[16];                                           // the 16 colours of this picture, as bright as we need them now
  for (int k = 0; k < 16 && emoji >= 0; k++) {
    uint32_t c = emojiColour[emoji][k];
    c = ((c | c << 16) & 0x07E0F81F) * k32 >> 5 & 0x07E0F81F;    // red, green and blue at once
    colour[k] = __builtin_bswap16((uint16_t)(c | c >> 16));
  }
  for (int top = 0; top < 240; top += STRIP_H) {
    strip.fillSprite(TFT_BLACK);
    if (emoji >= 0)
      for (int j = 0; j < EMOJI; j++) {
        int y = 44 + rise + j - top;
        if (y < 0 || y >= STRIP_H) continue;
        for (int i = 0; i < EMOJI; i++) {
          uint8_t two = emojiData[emoji][(j * EMOJI + i) / 2];   // one byte holds two points
          buf[y * 320 + 128 + i] = colour[i & 1 ? two & 15 : two >> 4];
        }
      }
    strip.setTextSize(1);
    strip.setTextDatum(middle_center);
    strip.setTextColor(tft.color565(g, g, g));
    strip.drawString(line1, 160, y1 + rise - top);
    strip.drawString(line2, 160, y1 + 34 + rise - top);
    strip.pushSprite(0, top);
    tft.waitDMA();
  }
}

void playIntro(struct tm& now) {
  updatePalette(now.tm_hour * 60 + now.tm_min);
  updateTexts(now);
  lgfx::PointerWrapper bigData;
  lgfx::VLWfont bigFont;
  bigData.set(font_big, sizeof(font_big));
  bigFont.loadFont(&bigData);
  tft.fillScreen(TFT_BLACK);
  tft.setBrightness(200);
  delay(1200);
  for (const Intro& page : INTRO) {
    char line1[80];
    snprintf(line1, sizeof(line1), "%s", page.text);
    char* line2 = strchr(line1, '\n');                           // cut the text at \n
    if (line2) *line2++ = 0;
    else line2 = line1 + strlen(line1);
    strip.setFont(&bigFont);
    if (max(strip.textWidth(line1), strip.textWidth(line2)) > 312) strip.setFont(&ukFont);   // too long: the smaller font
    for (uint32_t t0 = millis(); millis() - t0 < 800; ) {
      float t = 1 - (millis() - t0) / 800.0f;
      introPage(line1, line2, page.emoji, 1 - t * t * t);        // fast, then softly slower
    }
    introPage(line1, line2, page.emoji, 1);
    delay(*line2 ? 2700 : 2000);
    for (uint32_t t0 = millis(); millis() - t0 < 500; ) introPage(line1, line2, page.emoji, 1 - (millis() - t0) / 500.0f);
    introPage(line1, line2, page.emoji, 0);
    delay(250);
  }
  strip.setFont(&ukFont);                                        // bigFont disappears at the end of this function

  // finale: the heart grows, hearts fall, then the clock appears
  uint8_t realBg[3] = {bgC[0], bgC[1], bgC[2]};
  startRain(12);
  uint32_t t0 = millis(), last = t0;
  for (;;) {
    uint32_t ms = millis();
    float t = (ms - t0) / 1000.0f;
    if (t > 4.5f) break;
    float grow = easeInOut(clamp01(t / 2.5f));
    for (int c = 0; c < 3; c++) bgC[c] = realBg[c] * clamp01(t / 2.5f);
    uiA = clamp01((t - 3) / 1.4f);                               // the texts come last
    moveRain((ms - last) / 1000.0f);
    last = ms;
    int frame = (int)(t * 0.5f * HEART_FRAMES) % HEART_FRAMES;
    drawHeart(frame, 0.06f + 0.94f * grow);
    drawScreen();
  }
  for (int c = 0; c < 3; c++) bgC[c] = realBg[c];
  uiA = 1;
}

// ---------- looking at photos ----------
void fadeLight(int from, int to) {
  for (int k = 1; k <= 12; k++) { tft.setBrightness(from + (to - from) * k / 12); delay(14); }
}

// Sliding needs both photos in the memory, but a full photo takes 150 KB and we have about 50.
// So while they move we use small copies, 128 x 96, and stretch them. When the photo stops, the sharp one is drawn.
// The copies live in the memory of the heart and strip sprites, which are free while she looks at photos.
const int TW = 128, TH = 96;
uint16_t *thumbNow, *thumbOther;  // the photo on the screen, and the next one
int viewId = -1;                  // the photo she is looking at, -1 = none

// where a photo goes on a screen of 320x240: as big as possible, nothing cut off
bool fitPhoto(const char* path, float& x, float& y, float& scale) {
  int w, h;
  if (!jpegSize(path, w, h)) return false;
  scale = min(320.0f / w, 240.0f / h);
  x = (320 - w * scale) / 2;
  y = (240 - h * scale) / 2;
  return true;
}

// ---------- painting a photo ----------
// The library can draw a JPEG, but it makes a photo smaller by skipping points, and that looks broken.
// So we only let it unpack the file and do the rest ourselves. This is also where every photo gets its "formatting":
//   1. a quick look at a copy 8 times smaller: how dark and how bright is the photo? This copy, blurred, is the background
//   2. every pixel on the screen is the average of all the points behind it
//   3. a bit more contrast, colour and sharpness, because this small screen is a little pale
//   4. the screen has only 32 shades of red and blue and 64 of green. What rounding takes away goes to the neighbours,
//      so the average colour stays right and there are no stripes ("error diffusion")
const float PHOTO_CONTRAST = 0.25f;     // 0 = as it is ... 1 = very strong
const float PHOTO_COLOUR   = 1.12f;     // 1 = as it is
const float PHOTO_SHARP    = 0.4f;      // 0 = as it is
const float PHOTO_BACK     = 0.45f;     // how bright the background is

#pragma GCC push_options
#pragma GCC optimize ("O2")
struct PhotoPainter {
  File file;
  int W, H;                             // the size of the place we paint
  int sw, sh;                           // the photo as the decoder gives it
  bool small;                           // ...is it already made smaller by the decoder?
  int px, py, pw, ph;                   // where it goes
  uint8_t* mini = nullptr;              // the copy 8 times smaller
  int mw, mh;
  uint8_t* work = nullptr;              // all the buffers below are parts of this one
  uint8_t *rows, *line[3];              // points from the decoder; the last three finished lines (for the sharpness)
  uint8_t* spare = nullptr;             // free memory from outside for "rows"...
  size_t spareSize = 0;                 // ...and how much of it
  uint16_t* wide;                       // one row of points, already as wide as on the screen
  uint32_t* sum;                        // the line that is being added up
  int16_t *err, *errNext;               // what rounding took away
  int rowTop, rowCount, outY, ready;
  uint32_t filled;                      // how much of the line is added up already
  uint8_t curve[256];                   // contrast: old brightness -> new brightness
  uint16_t* out;                        // finished pixels go here, "outRows" lines at a time
  int outRows;
  void (*show)(PhotoPainter&, int top, int n);

  static uint32_t readFile(void* p, uint8_t* buf, uint32_t n) {
    PhotoPainter* me = (PhotoPainter*)p;
    if (buf) return me->file.read(buf, n);
    me->file.seek(me->file.position() + n);
    return n;
  }
  static uint32_t takeMini(void* p, void* data, JRECT* r) {
    PhotoPainter* me = (PhotoPainter*)p;
    const uint8_t* s = (const uint8_t*)data;
    for (uint32_t y = r->top; y <= r->bottom; y++)
      for (uint32_t x = r->left; x <= r->right; x++, s += 3)
        if ((int)x < me->mw && (int)y < me->mh) memcpy(me->mini + (y * me->mw + x) * 3, s, 3);
    return 1;
  }
  // the decoder gives small squares, from left to right. We collect a whole row of squares, then use its lines one by one
  static uint32_t takeSquare(void* p, void* data, JRECT* r) {
    PhotoPainter* me = (PhotoPainter*)p;
    if ((int)r->top != me->rowTop) { me->useRows(); me->rowTop = r->top; }
    me->rowCount = r->bottom - r->top + 1;
    const uint8_t* s = (const uint8_t*)data;
    // the decoder adds its own pattern against stripes. We have a better way, so we take it off again
    static const int8_t PATTERN[4][4] = {{0, 4, 1, 5}, {-2, 2, -1, 3}, {1, 5, 0, 4}, {-1, 3, -2, 2}};
    for (uint32_t y = r->top; y <= r->bottom; y++) {
      uint8_t* to = me->rows + ((y - r->top) * me->sw + r->left) * 3;
      for (uint32_t x = r->left; x <= r->right; x++)
        for (int k = 0, d = me->small ? 1 : PATTERN[y & 3][x & 3]; k < 3; k++, s++) {
          int v = *s == 0 || *s == 255 ? *s : *s - d;
          *to++ = v < 0 ? 0 : v > 255 ? 255 : v;
        }
    }
    return 1;
  }

  void useRows() {
    for (int j = 0; j < rowCount; j++) {
      const uint8_t* s = rows + j * sw * 3;
      // across: every pixel = the average of the points behind it. All positions are counted in 1/pw of a point
      uint16_t* w = wide;
      int x = 0, left = pw;                                       // the point, and how much of it is not used yet
      for (int i = 0; i < pw; i++) {
        int need = sw;
        uint32_t r = 0, g = 0, b = 0;
        while (need > 0) {
          int part = left < need ? left : need;
          r += s[0] * part; g += s[1] * part; b += s[2] * part;
          need -= part; left -= part;
          if (!left) { left = pw; if (++x < sw) s += 3; }
        }
        *w++ = r * 16 / sw; *w++ = g * 16 / sw; *w++ = b * 16 / sw;
      }
      // down: the same with whole lines
      uint32_t have = ph;
      while (have && ready < ph) {
        uint32_t part = sh - filled < have ? sh - filled : have;
        for (int i = 0; i < pw * 3; i++) sum[i] += wide[i] * part;
        filled += part; have -= part;
        if (filled == (uint32_t)sh) {
          uint8_t* l = line[ready % 3];
          for (int i = 0; i < pw * 3; i++) { l[i] = sum[i] / (sh * 16); sum[i] = 0; }
          filled = 0;
          ready++;
          if (ready > 1) paintLine(ready - 2);                    // the line before: now we know its lower neighbour too
        }
      }
    }
    rowCount = 0;
  }

  // the background at this place: the small blurred copy, stretched over everything
  void background(int x, int y, int c[3]) {
    float k = W * mh > H * mw ? (float)mw / W : (float)mh / H;    // covers the whole place
    float fx = (x - W / 2) * k + mw / 2.0f - 0.5f, fy = (y - H / 2) * k + mh / 2.0f - 0.5f;
    if (fx < 0) fx = 0;  if (fx > mw - 1.01f) fx = mw - 1.01f;
    if (fy < 0) fy = 0;  if (fy > mh - 1.01f) fy = mh - 1.01f;
    int ix = fx, iy = fy;
    float tx = fx - ix, ty = fy - iy;
    const uint8_t *a = mini + (iy * mw + ix) * 3, *b = a + mw * 3;
    for (int i = 0; i < 3; i++)
      c[i] = ((a[i] * (1 - tx) + a[i + 3] * tx) * (1 - ty) + (b[i] * (1 - tx) + b[i + 3] * tx) * ty) * PHOTO_BACK * 16;
  }

  // one line of the place we paint. l = the line of the photo, -1 = only background
  void paintLine(int l) {
    uint16_t* o = out + (outY % outRows) * W;
    int16_t* e = err + 3;
    int16_t* n = errNext + 3;
    memset(errNext, 0, (W + 2) * 6);
    const uint8_t *m = nullptr, *up = nullptr, *down = nullptr;
    if (l >= 0) {
      m = line[l % 3];
      up = l ? line[(l - 1) % 3] : m;
      down = l + 1 < ph ? line[(l + 1) % 3] : m;
    }
    const int sat = PHOTO_COLOUR * 256, sharp = PHOTO_SHARP * 64;
    for (int x = 0; x < W; x++, e += 3, n += 3) {
      int c[3], i = x - px;
      if (l < 0 || i < 0 || i >= pw) background(x, outY, c);
      else {
        const uint8_t* p = m + i * 3;
        const uint8_t *le = i ? p - 3 : p, *ri = i + 1 < pw ? p + 3 : p, *u = up + i * 3, *d = down + i * 3;
        int bright = (77 * p[0] + 150 * p[1] + 29 * p[2]) >> 8;                       // the brightness of this pixel...
        int around = (77 * (le[0] + ri[0] + u[0] + d[0]) + 150 * (le[1] + ri[1] + u[1] + d[1]) + 29 * (le[2] + ri[2] + u[2] + d[2])) >> 10;
        int b = bright + ((bright - around) * sharp >> 5);                            // ...a little further away from its neighbours
        b = curve[b < 0 ? 0 : b > 255 ? 255 : b];
        int gain = b * sat / (bright + 8);                                            // the colour grows together with the brightness
        if (gain > 2 * sat) gain = 2 * sat;
        int most = 0;
        for (int k = 0; k < 3; k++) {
          c[k] = b * 16 + ((p[k] - bright) * gain >> 4);
          if (c[k] > most) most = c[k];
        }
        if (most > 4080) for (int k = 0; k < 3; k++) c[k] = c[k] * 4080 / most;       // too bright: darker, but still the same colour
      }
      uint16_t v = 0;
      for (int k = 0; k < 3; k++) {
        int want = c[k] + e[k] / 16;
        want = want < 0 ? 0 : want > 4080 ? 4080 : want;                              // 4080 = 255 * 16
        int most = k == 1 ? 63 : 31;
        int got = (want * most + 2040) / 4080;                                        // the nearest shade the screen has
        int lost = want - got * 4080 / most;
        e[k + 3] += lost * 7; n[k - 3] += lost * 3; n[k] += lost * 5; n[k + 3] += lost;
        v = v << (k == 1 ? 6 : 5) | got;
      }
      o[x] = __builtin_bswap16(v);
    }
    int16_t* swap = err; err = errNext; errNext = swap;
    outY++;
    if (outY % outRows == 0 || outY == H) show(*this, (outY - 1) / outRows * outRows, (outY - 1) % outRows + 1);
  }

  void prepareCurve() {
    uint16_t dim[256] = {0}, strong[256] = {0};
    int n = mw * mh, dark = 0, light = 255;
    for (int i = 0; i < n; i++) {
      const uint8_t* p = mini + i * 3;
      dim[(77 * p[0] + 150 * p[1] + 29 * p[2]) >> 8]++;                               // brightness
      strong[max(p[0], max(p[1], p[2]))]++;                                           // the strongest of the three colours
    }
    for (int c = 0; dark < 255 && (c += dim[dark]) < n / 100; ) dark++;               // 1% is darker than this...
    for (int c = 0; light > 0 && (c += strong[light]) < n / 100; ) light--;           // ...and 1% is stronger than this
    float a = min(dark, 40) * 0.8f, b = min(255.0f, max(light, 190) * 1.06f);         // stretch it, but not too much
    for (int i = 0; i < 256; i++) {
      float t = clamp01((i - a) / (b - a));
      t += (t * t * (3 - 2 * t) - t) * PHOTO_CONTRAST;                                // an S: dark darker, bright brighter
      curve[i] = t * 255 + 0.5f;
    }
  }
  void blurMini() {
    uint8_t* old = work;                                          // free now
    for (int pass = 0; pass < 2; pass++) {
      memcpy(old, mini, mw * mh * 3);
      for (int y = 0; y < mh; y++) for (int x = 0; x < mw; x++) for (int k = 0; k < 3; k++) {
        int s = 0;
        for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) {
          int yy = y + j < 0 ? 0 : y + j >= mh ? mh - 1 : y + j, xx = x + i < 0 ? 0 : x + i >= mw ? mw - 1 : x + i;
          s += old[(yy * mw + xx) * 3 + k];
        }
        mini[(y * mw + x) * 3 + k] = s / 9;
      }
    }
  }

  // false = it's not possible (no memory, or a strange file): then the library draws it the old way
  bool paint(const char* path, int width, int height, uint16_t* buf, int bufRows, void (*fn)(PhotoPainter&, int, int)) {
    W = width; H = height; out = buf; outRows = bufRows; show = fn;
    uint8_t* pool = (uint8_t*)malloc(3900);
    bool ok = false;
    lgfxJdec jd;
    file = LittleFS.open(path, "r");
    if (pool && file && lgfx_jd_prepare(&jd, readFile, pool, 3900, this) == JDR_OK) {
      int fw = jd.width, fh = jd.height, div = 0;
      float scale = min((float)W / fw, (float)H / fh);
      while (div < 2 && scale * (2 << div) <= 1.0f) div++;        // much too big: the decoder can give half of the points
      small = div > 0;
      sw = fw >> div; sh = fh >> div; mw = fw >> 3; mh = fh >> 3;
      pw = min(W, (int)(fw * scale + 0.5f)); ph = min(H, (int)(fh * scale + 0.5f));
      px = (W - pw) / 2; py = (H - ph) / 2;
      size_t forRows = sw * (16 >> div) * 3, all = pw * 3 * (3 + 2 + 4) + (W + 2) * 12 + 16;
      if (forRows > spareSize) all += forRows;
      size_t forMini = mw * mh * 3;
      if (mw > 1 && mh > 1 && forMini < 6000) {
        mini = (uint8_t*)malloc(forMini);
        work = (uint8_t*)malloc(max(all, forMini));
      }
      if (mini && work && lgfx_jd_decomp(&jd, takeMini, 3) == JDR_OK) {
        prepareCurve();
        blurMini();
        sum = (uint32_t*)work;  err = (int16_t*)(sum + pw * 3);  errNext = err + (W + 2) * 3;  wide = (uint16_t*)(errNext + (W + 2) * 3);
        for (int k = 0; k < 3; k++) line[k] = (uint8_t*)(wide + pw * 3) + k * pw * 3;
        rows = forRows > spareSize ? line[2] + pw * 3 : spare;
        memset(work, 0, all);
        rowTop = rowCount = outY = ready = filled = 0;
        file.seek(0);
        if (lgfx_jd_prepare(&jd, readFile, pool, 3900, this) == JDR_OK) {
          while (outY < py) paintLine(-1);
          ok = lgfx_jd_decomp(&jd, takeSquare, div) == JDR_OK;
          useRows();
          if (ready) paintLine(ready - 1);
          while (outY < H) paintLine(-1);
        }
      }
    }
    if (file) file.close();
    free(pool); free(mini); free(work);
    mini = work = nullptr;
    return ok;
  }
};
#pragma GCC pop_options

void makeThumb(int id, uint16_t* buf) {
  char path[16];
  float x, y, scale;
  photoPath(id, path, sizeof(path));
  PhotoPainter painter;
  if (painter.paint(path, TW, TH, buf, TH, [](PhotoPainter&, int, int) { })) return;
  // it did not work: the simple way
  LGFX_Sprite small(&tft);
  small.setBuffer(buf, TW, TH, 16);
  small.fillSprite(TFT_BLACK);
  if (fitPhoto(path, x, y, scale)) jpgTo(small, path, x * 0.4f, y * 0.4f, scale * 0.4f);
}

// the dots at the top (the long one = this photo) and the x. pos can be between two photos while they slide
void drawPhotoUI(LGFX_Sprite& g, int top, float pos, int n) {
  if (n > 25) {                                                  // too many for dots: "12 / 40"
    char t[16];
    snprintf(t, sizeof(t), "%d / %d", (int)(pos + 0.5f) + 1, n);
    g.fillSmoothRoundRect(115, 4 - top, 90, 24, 12, tft.color565(25, 20, 25));
    g.setFont(&smallFont);
    g.setTextSize(1);
    g.setTextDatum(middle_center);
    g.setTextColor(TFT_WHITE);
    g.drawString(t, 160, 17 - top);
  } else if (n > 1) {
    float gap = min(13.0f, 200.0f / n), longer = 16;
    float width = (n - 1) * gap + longer, x = 160 - width / 2;
    g.fillSmoothRoundRect(x - 10, 6 - top, width + 22, 17, 8, tft.color565(25, 20, 25));
    for (int k = 0; k < n; k++) {
      float near = clamp01(1 - fabsf(pos - k));                  // 1 = this photo, 0 = another one
      float w = 5 + (longer - 3) * near;
      uint8_t c = 125 + 130 * near;
      g.fillSmoothRoundRect(x, 12 - top, w, 5, 2, tft.color565(c, c, c));
      x += gap + (longer - 3) * near;
    }
  }
  g.fillSmoothCircle(298, 22 - top, 15, rgb(cardC));             // the x: back to the clock
  g.drawWideLine(292, 16 - top, 304, 28 - top, 1.3f, TFT_WHITE);
  g.drawWideLine(304, 16 - top, 292, 28 - top, 1.3f, TFT_WHITE);
}

// draw the sharp photo. The dots and the x are painted on every piece before it goes to the screen, so they never blink
float uiPos;                      // for the dots: which photo...
int uiCount;                      // ...of how many
void drawSharp(int id, int k, int n) {
  char path[16];
  float x, y, scale;
  photoPath(id, path, sizeof(path));
  uint32_t t0 = millis();
  uiPos = k;
  uiCount = n;
  PhotoPainter painter;
  painter.spare = (uint8_t*)(thumbOther + 320 * 16);             // 25600 bytes are free: two pieces of 8 lines, then the points
  painter.spareSize = 320 * 16 * 3;
  tft.startWrite();
  bool ok = painter.paint(path, 320, 240, thumbOther, 8, [](PhotoPainter& p, int top, int rows) {
    if (top < 40) {
      LGFX_Sprite ui(&tft);
      ui.setBuffer(p.out, 320, rows, 16);
      drawPhotoUI(ui, top, uiPos, uiCount);
    }
    tft.waitDMA();                                               // the previous piece is sent: now send this one...
    tft.pushImageDMA(0, top, 320, rows, (const lgfx::swap565_t*)p.out);
    p.out = p.out == thumbOther ? thumbOther + 320 * 8 : thumbOther;     // ...and paint the next one in the other place
  });
  tft.waitDMA();
  tft.endWrite();
  Serial.printf("photo %d: %s, %u ms\n", id, ok ? "painted" : "the simple way", (unsigned)(millis() - t0));
  if (ok) return;

  ok = fitPhoto(path, x, y, scale);                              // it did not work: the simple way
  if (ok) {
    tft.setClipRect(0, STRIP_H, 320, 240 - STRIP_H);
    ok = jpgTo(tft, path, x, y, scale);
    tft.clearClipRect();
  }
  LGFX_Sprite head(&tft);
  head.setBuffer(thumbOther, 320, STRIP_H, 16);                  // 25600 bytes: fits into both sprites
  head.fillSprite(TFT_BLACK);
  if (ok) jpgTo(head, path, x, y, scale);
  drawPhotoUI(head, 0, k, n);
  head.pushSprite(0, 0);
  tft.waitDMA();
  if (!ok) {
    tft.setFont(&ukFont); tft.setTextSize(1); tft.setTextDatum(middle_center);
    tft.setTextColor(TFT_WHITE);
    tft.drawString("Це фото не відкривається", 160, 120);
    tft.setFont(&fonts::Font0);
  }
}

void openPhotos(int id) {
  thumbNow = (uint16_t*)heart.getBuffer();
  thumbOther = (uint16_t*)strip.getBuffer();
  viewId = id;
  fadeLight(dayLight, 0);
  tft.fillScreen(TFT_BLACK);
  drawSharp(id, findPhoto(id), photoCount);
  makeThumb(id, thumbNow);
  fadeLight(0, dayLight);
}

// two pixels at once: a + (b - a) * t / 32, for red, green and blue together
inline uint32_t mix565(uint32_t a, uint32_t b, uint32_t t) { return ((a * (32 - t) + b * t) >> 5) & 0x07E0F81F; }
inline uint32_t spread(uint16_t c) { c = __builtin_bswap16(c); return (c | (uint32_t)c << 16) & 0x07E0F81F; }

// one picture of the movement. off = how far the photo has moved (320 = gone), dir 1 = to the left, -1 = to the right
void slideFrame(uint16_t* block[2], int dir, int off, bool hasOther, float pos, int n) {
  const int ROWS = 8;
  const uint32_t bg = 0;                                         // black
  int fadeOld = off * 28 / 320, fadeNew = 20 - off * 20 / 320;   // the old one melts away, the new one appears
  static uint32_t line[2][TW + 1];                               // one stretched row of each photo
  tft.startWrite();
  for (int top = 0; top < 240; top += ROWS) {
    uint16_t* out = block[(top / ROWS) & 1];
    for (int r = 0; r < ROWS; r++) {
      int sy = (top + r) * (TH - 1) * 32 / 239, j = sy >> 5, fy = sy & 31;
      for (int p = 0; p < 2; p++) {
        if (p == 1 && !hasOther) { for (int i = 0; i <= TW; i++) line[1][i] = bg; continue; }
        const uint16_t* a = (p ? thumbOther : thumbNow) + j * TW;
        const uint16_t* b = j + 1 < TH ? a + TW : a;
        int fade = p ? fadeNew : fadeOld;
        for (int i = 0; i < TW; i++) line[p][i] = mix565(mix565(spread(a[i]), spread(b[i]), fy), bg, fade);
        line[p][TW] = line[p][TW - 1];
      }
      uint16_t* o = out + r * 320;
      for (int x = 0; x < 320; x++) {
        int px = x + dir * off, p = 0;                           // which point of which photo is here?
        if (px < 0 || px >= 320) { px -= dir * 320; p = 1; }
        int sx = px * (TW - 1) * 32 / 319;
        uint32_t c = mix565(line[p][sx >> 5], line[p][(sx >> 5) + 1], sx & 31);
        o[x] = __builtin_bswap16((uint16_t)(c | c >> 16));
      }
    }
    if (top < 40) {
      LGFX_Sprite ui(&tft);
      ui.setBuffer(out, 320, ROWS, 16);
      drawPhotoUI(ui, top, pos, n);
    }
    tft.waitDMA();                                               // the previous block is sent: now send this one
    tft.pushImageDMA(0, top, 320, ROWS, (const lgfx::swap565_t*)out);
  }
  tft.waitDMA();
  tft.endWrite();
}

// go from photo k to photo "to". to = -1: there is nothing there, so just a little bounce
void turnPhoto(int k, int to, int dir) {
  int n = photoCount;
  int id = to >= 0 && to < n ? photoIds[to] : -1;
  uint16_t* block[2];
  if (id >= 0) makeThumb(id, thumbOther);                        // first this: it needs memory too, but gives it back
  for (auto& b : block) b = (uint16_t*)heap_caps_malloc(320 * 8 * 2, MALLOC_CAP_DMA);
  if (block[0] && block[1]) {
    int total = id >= 0 ? 420 : 320, frames = 0;
    for (uint32_t t0 = millis(); ; frames++) {
      float t = clamp01((millis() - t0) / (float)total);
      float e = 1 - (1 - t) * (1 - t) * (1 - t);                 // fast at first, stops softly
      if (id >= 0) slideFrame(block, dir, 320 * e, true, lerpf(k, to, e), n);
      else slideFrame(block, dir, 46 * sinf(t * PI), false, k, n);
      if (t >= 1) break;
    }
    Serial.printf("slide: %d frames\n", frames);
  } else tft.fillScreen(TFT_BLACK);                              // no memory for the movement: just change the photo
  free(block[0]); free(block[1]);
  if (id >= 0) { uint16_t* sw = thumbNow; thumbNow = thumbOther; thumbOther = sw; viewId = id; k = to; }
  drawSharp(viewId, k, n);
}

// ---------- the scratch card with a reminder ----------
// The words lie under a pink foil. A map of small squares (2x2 pixels) remembers where she has rubbed it off.
const int FX = 12, FY = 42, FW = 148, FH = 93;   // the foil: left, top, and its size in squares
uint8_t rubbed[(FW * FH + 7) / 8];
int rubbedCount = 0, foilTotal = 0;
bool foilGone = false;
String reasonLine[8];
int reasonLines = 0;
uint32_t reasonAt = 0;

bool isRubbed(int i, int j) { int k = j * FW + i; return rubbed[k >> 3] >> (k & 7) & 1; }
void rub(int i, int j) {
  if (i < 0 || j < 0 || i >= FW || j >= FH || isRubbed(i, j)) return;
  int k = j * FW + i;
  rubbed[k >> 3] |= 1 << (k & 7);
  rubbedCount++;
}

// rub a round place with the radius of a finger
void rubAt(int x, int y) {
  const int R = 10;
  int ci = (x - FX) / 2, cj = (y - FY) / 2;
  for (int j = -R; j <= R; j++)
    for (int i = -R; i <= R; i++)
      if (i * i + j * j <= R * R) rub(ci + i, cj + j);
}

void drawReason(int top) {
  strip.fillSprite(rgb(cardC));
  strip.setFont(&ukFont);
  strip.setTextSize(1);
  strip.setTextDatum(middle_center);
  label("Маленьке нагадування", 150, 22 - top, blend(topC, WHITE_C, 0.3f));
  int step = reasonLines > 6 ? 21 : 26;
  for (int k = 0; k < reasonLines; k++)
    label(reasonLine[k].c_str(), 160, 135 + (2 * k - reasonLines + 1) * step / 2 - top, TFT_WHITE);
  strip.fillSmoothCircle(298, 22 - top, 15, rgb(btnC));          // the x
  strip.drawWideLine(292, 16 - top, 304, 28 - top, 1.3f, TFT_WHITE);
  strip.drawWideLine(304, 16 - top, 292, 28 - top, 1.3f, TFT_WHITE);

  if (!foilGone && top + STRIP_H > FY && top < FY + FH * 2) {
    // the foil is painted in the memory of the big heart, which is free now, then copied where it's not rubbed off
    uint16_t* paint = (uint16_t*)heart.getBuffer();
    uint16_t* out = (uint16_t*)strip.getBuffer();
    static uint16_t shade[136];                                  // the gradient, from the top left to the bottom right
    if (top < FY) for (int k = 0; k < 136; k++) {
      float t = k / 135.0f;
      shade[k] = __builtin_bswap16(t < 0.5f ? blend(topC, WHITE_C, 0.35f - 0.7f * t) : blend(topC, btnC, 2 * t - 1));
    }
    for (int y = 0; y < STRIP_H; y++)
      for (int x = FX; x < FX + FW * 2; x++) paint[y * 320 + x] = shade[(x + top + y) >> 2];
    LGFX_Sprite foil(&tft);
    foil.setBuffer(paint, 320, STRIP_H, 16);
    flatHeart(foil, 160, 100 - top, 20, blend(topC, WHITE_C, 0.75f));
    foil.setFont(&ukFont);
    foil.setTextDatum(middle_center);
    foil.setTextColor(rgb(bgC));
    foil.drawString("Зітри пальцем", 160, 176 - top);
    for (int y = 0; y < STRIP_H; y++) {
      int j = (top + y - FY) >> 1;
      if (top + y < FY || j >= FH) continue;
      for (int i = 0; i < FW; i++) {
        if (isRubbed(i, j)) continue;
        int k = y * 320 + FX + 2 * i;
        out[k] = paint[k];
        out[k + 1] = paint[k + 1];
      }
    }
  }
  drawRain(top);
  strip.pushSprite(0, top);
  tft.waitDMA();
}

// draw only the strips between these two rows
void drawReasonRows(int from, int to) {
  for (int top = 0; top < 240; top += STRIP_H)
    if (top + STRIP_H > from && top <= to) drawReason(top);
}

void openReason(int id) {
  reasonOpen = id;
  String text = loadReason(id);
  strip.setFont(&ukFont);
  strip.setTextSize(1);
  reasonLines = 0;
  int pos = 0, len = text.length();
  while (pos < len && reasonLines < 8) {                         // word by word into lines
    String line;
    while (pos < len) {
      int sp = text.indexOf(' ', pos);
      if (sp < 0) sp = len;
      String test = line.length() ? line + " " + text.substring(pos, sp) : text.substring(pos, sp);
      if (line.length() && strip.textWidth(test.c_str()) > 280) break;
      line = test;
      pos = sp + 1;
    }
    reasonLine[reasonLines++] = line;
  }
  memset(rubbed, 0, sizeof(rubbed));
  rubbedCount = 0;
  const int C = 9;                                               // round corners: the foil is "missing" there
  for (int j = 0; j < C; j++)
    for (int i = 0; i < C; i++)
      if ((C - i) * (C - i) + (C - j) * (C - j) > C * C) { rub(i, j); rub(FW - 1 - i, j); rub(i, FH - 1 - j); rub(FW - 1 - i, FH - 1 - j); }
  foilTotal = FW * FH - rubbedCount;
  rubbedCount = 0;
  foilGone = false;
  raining = false;
  reasonOn = true;
  reasonAt = millis();
  fadeLight(dayLight, 0);
  drawReasonRows(0, 239);
  fadeLight(0, dayLight);
}

void closeReason() {
  if (foilGone) dropReason(reasonOpen);                          // read: its heart disappears
  raining = false;
  reasonOn = false;                                              // not rubbed yet: the small heart stays
  reasonOpen = -1;
}

// runs all the time while the card is on the screen
void reasonLoop() {
  static bool touching = false;
  static uint32_t downAt = 0, lastAt = 0, rainAt = 0;
  static int32_t startX = 0, startY = 0, px = 0, py = 0;
  uint32_t ms = millis();
  int32_t x, y;
  if (readTouch(x, y)) {
    lastAt = reasonAt = ms;
    if (!touching) { touching = true; downAt = ms; }
    if (ms - downAt < 25) { startX = px = x; startY = py = y; return; }     // the first reading can be wrong
    int dx = x - px, dy = y - py, dist = max(abs(dx), abs(dy));
    if (!foilGone && startY > 38 && dist < 110) {
      int steps = dist / 6 + 1;
      for (int k = 1; k <= steps; k++) rubAt(px + dx * k / steps, py + dy * k / steps);
      drawReasonRows(min(py, y) - 22, max(py, y) + 22);
    }
    px = x; py = y;
  } else if (touching && ms - lastAt > 60) {
    touching = false;
    if (startX > 250 && startY < 54) { closeReason(); return; }             // the x
  }
  if (!foilGone && rubbedCount > foilTotal * 0.6f) {             // enough: the rest disappears by itself
    for (int part = 0; part < 8; part++) {
      for (int j = 0; j < FH; j++) for (int i = 0; i < FW; i++)
        if (((i / 3 * 5 + j / 3 * 3) & 7) == part) rub(i, j);
      drawReasonRows(FY, FY + FH * 2);
    }
    foilGone = true;
    reasonRead = true;
    startRain(6);
    rainAt = ms = millis();
  }
  if (raining) {
    moveRain((ms - rainAt) / 1000.0f);
    rainAt = ms;
    drawReasonRows(0, 239);
  } else delay(3);
  if (ms - reasonAt > 300000) closeReason();                     // forgotten for 5 minutes
}

// ---------- settings: what the finger does ----------
float setFrom = 0;
uint32_t setAt = 0;

void showSettings(bool open) {
  setOpen = open;
  setFrom = setE;
  setAt = millis();
  if (open) { setPage = P_TILES; raining = false; }
  wifiSure = false;
}

// + and - on the timer page: change the chosen part (hours, minutes or seconds)
void changeTimer(int steps) {
  const int unitSec[] = {3600, 60, 1};
  int32_t left = (timerNow() + 999) / 1000;                      // whole seconds left now
  int32_t change = steps * unitSec[timerUnit];
  if (left + change < 0) change = timerUnit == 0 ? 0 : -left;    // not below zero
  if (left + change > 86399) change = 0;                         // not over 23:59:59
  timerSet = constrain(timerSet + change, 0, 86399);
  if (timerRun) {
    timerDue += change * 1000;
    if ((int32_t)(timerDue - millis()) < 1000) timerDue = millis() + 1000;
  } else timerLeft = (left + change) * 1000;
}

void setLight(int light) {
  dayLight = light;
  tft.setBrightness(light);
}

// automatic brightness: 200 in the day, 60 at night, and an hour of slow change between them
int autoLight(int minuteOfDay) {
  if (minuteOfDay >= 1320 || minuteOfDay < 360) return 60;                  // night: 22:00-6:00
  if (minuteOfDay >= 1260) return map(minuteOfDay, 1260, 1320, 200, 60);    // 21:00-22:00: slowly down
  if (minuteOfDay < 420)   return map(minuteOfDay, 360, 420, 60, 200);      // 6:00-7:00: slowly up
  return 200;
}

// a tap at fingerX, fingerY. Returns true if she wants to see the photos
bool settingsTap(int minuteOfDay) {
  if (setPage == P_TILES) {
    if (fingerY < 30) { if (fingerX > 260) showSettings(false); return false; }
    int k = constrain(fingerX * 3 / 320, 0, 2) + (fingerY < 126 ? 0 : 3);
    if (k == 0) return photoCount > 0;
    if (k == 1) setPage = P_TIMER;
    if (k == 2) setPage = P_WATCH;
    if (k == 3) setPage = P_LIGHT;
    if (k == 5) setPage = P_WIFI;
    return false;
  }
  if (fingerY < 48 && fingerX < 130) { setPage = P_TILES; wifiSure = false; return false; }     // Back
  bool left = fingerX < 160, bottom = fingerY >= 156;
  if (setPage == P_TIMER) {
    if (!bottom) { 
      if (fingerX < 68) changeTimer(-1);
      else if (fingerX > 252) changeTimer(1);
      else timerUnit = constrain((fingerX - 64) / 64, 0, 2);                // she tapped the hours, minutes or seconds
    }
    else if (!left) { timerRun = false; timerLeft = timerSet * 1000; }       // Reset
    else if (timerRun) { timerLeft = timerNow(); timerRun = false; }        // Pause
    else if (timerLeft > 0) { timerSet = timerSet ? timerSet : timerLeft / 1000; timerDue = millis() + timerLeft; timerRun = true; }   // Start
  } else if (setPage == P_WATCH && bottom) {
    if (!left) { watchSum = 0; watchStart = millis(); }                     // Reset
    else if (watchRun) { watchSum = watchNow(); watchRun = false; }         // Stop
    else { watchStart = millis(); watchRun = true; }                        // Start
  } else if (setPage == P_LIGHT && bottom) {
    lightUser = lightUser ? 0 : dayLight;
    prefs.putInt("light", lightUser);
    if (!lightUser) setLight(autoLight(minuteOfDay));
  } else if (setPage == P_WIFI && bottom) {
    if (!wifiSure) wifiSure = true;
    else { prefs.putBool("portal", true); delay(100); ESP.restart(); }      // connectWifi() opens the setup page
  }
  return false;
}

// Connect to Wi-Fi. We keep our OWN copy of the name and password, so a power cut never erases them.
void connectWifi() {
  String ssid = prefs.getString("ssid", "");
  String pass = prefs.getString("pass", "");
  bool ok = false;
  bool portal = prefs.getBool("portal", false);   // she pressed "Change Wi-Fi" in the settings
  if (portal) prefs.putBool("portal", false);

  if (ssid.length() && !portal) {                         // we know a network: keep trying for up to 10 minutes
    showMsg("Підключаюсь до Wi-Fi...", "Інша мережа? Тримай палець 2 с");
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

  ukData.set(font_uk, sizeof(font_uk));
  ukFont.loadFont(&ukData);                    // our Ukrainian font
  smallData.set(font_small, sizeof(font_small));
  smallFont.loadFont(&smallData);

  prefs.begin("clock", false);                 // open storage "clock"
  tzChoice = prefs.getString("tzmode", "auto"); // default: find it by the internet address

  wm.addParameter(&tzParam);
  wm.setAPCallback(onPortalStart);
  wm.setSaveParamsCallback(onSaveParams);

  connectWifi();                               // Wi-Fi FIRST: it needs a lot of memory
  String tz = tzChoice == "warsaw" ? String(TZ_WARSAW) : tzChoice == "kyiv" ? String(TZ_KYIV)
            : prefs.getString("tzrule", TZ_KYIV);          // auto: start with the last one we found
  configTzTime(tz.c_str(), "pool.ntp.org", "time.google.com");

  storageOK = LittleFS.begin(true);            // photo storage (prepared by itself the first time)
  loadQueue();                                 // messages that were waiting before the power went out
  loadPhotoList();
  loadDays();
  loadReasonList();
  meetYear = prefs.getInt("meety", 0);
  meetMonth = prefs.getInt("meetm", 0);
  meetDay = prefs.getInt("meetd", 0);
  lightUser = prefs.getInt("light", 0);
  introNow = prefs.getBool("intro", false);    // Ihor sent /gift: play the opening after this start

  // then the heart and the sprites, from the memory that is left
  heart.setColorDepth(16);
  heart.createSprite(HW, HH);
  strip.setColorDepth(16);
  strip.createSprite(320, STRIP_H);
  Serial.printf("photos: %d, storage %u of %u bytes used\n", (int)photoCount,
                (unsigned)LittleFS.usedBytes(), (unsigned)LittleFS.totalBytes());
  Serial.printf("usable memory: %u, biggest block %u\n",
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));

  // Telegram runs in the background on core 0 (the heart runs on core 1)
  clockTask = xTaskGetCurrentTaskHandle();
  xTaskCreatePinnedToCore(telegramTask, "telegram", 12288, nullptr, 1, nullptr, 0);
  tft.fillScreen(TFT_BLACK);
}

void loop() {
  struct tm now;
  if (!getLocalTime(&now, 0)) return;       // no time yet: try again
  static long shownShift = 0;
  static bool newDay = false;
  static uint32_t previewAt = 0;
  if (testShift && millis() - testAt > 300000) testShift = 0;               // /day is over
  if (daysChanged) { daysChanged = false; lastMinute = -1; newDay = true; }
  if (testShift != shownShift) { shownShift = testShift; lastMinute = -1; newDay = true; }
  if (newDay) previewAt = millis();
  if (testShift) { time_t t = time(nullptr) + testShift; localtime_r(&t, &now); }

  static bool isOpen = false;               // is the message card open (or opening)?
  static bool redraw = true;
  static uint32_t animStart = 0, openedAt = 0;
  static float animFrom = 0;
  static uint32_t photoAt = 0, photoSince = 0, alertAt = 0;

  // ----- the opening -----
  if (introNow && !isOpen && viewId < 0 && !reasonOn && !setOpen && setE <= 0) {
    playIntro(now);
    introNow = false;
    prefs.putBool("intro", false);          // only once
    lastMinute = -1;
    return;
  }

  // ----- a message arrived -----
  if (newMsg) {
    String text = msgBuf;
    int more = photosIn(text), last = qCount - 1;
    int before = more && last >= 0 && !(isOpen && qPos == last) ? photosIn(loadMsg(last)) : 0;
    if (before) {                           // several photos in a row are one message
      String old = loadMsg(last);
      int n = before + more;
      storeMsg(last, old.substring(0, old.indexOf(',') + 1) + String(n) + String(PHOTO_END) + "Я надіслав тобі " + String(n) + " фото ❤");
    } else {
      if (qCount == MAXQ) { dropFirst(1); if (qPos > 0) qPos--; }
      addMsg(text);
    }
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

  // ----- the timer ends: wherever she is, show it -----
  if (timerRun && timerNow() == 0) {
    timerRun = false;
    timerLeft = 0;
    if (reasonOn) closeReason();
    viewId = -1;
    drawHeart(0, lerpf(1.0f, 0.36f, openE));                    // photos and the scratch card use its memory
    showSettings(true);
    setE = setFrom = 1;
    setPage = P_TIMER;
    alertOn = true;
    alertAt = millis();
    startRain(60);
    redraw = true;
  }

  // ----- little reminders -----
  if (reasonOn) {
    reasonLoop();
    if (!reasonOn) {                                            // closed: back to the clock
      updateMinis();
      fadeLight(dayLight, 0);
      drawHeart(0, 1.0f);
      drawScreen();
      fadeLight(0, dayLight);
      redraw = true;
    }
    return;
  }
  if (updateMinis()) redraw = true;

  // ----- finger: a short tap, a long hold, or a swipe -----
  static uint32_t lastTap = 0, lastTouch = 0, downAt = 0;
  static int32_t downX = 0, downY = 0;
  static bool down = false, held = false, swiped = false;
  static int far = 0;
  int32_t tx, ty;
  int swipe = 0;                            // 1 = finger moved left, -1 = right
  int pull = 0;                             // 1 = finger moved down, -1 = up
  bool settings = setOpen || setE > 0;
  bool close = false, tap = false, hold = false;
  if (readTouch(tx, ty)) {
    lastTouch = millis();
    if (!down) { down = true; held = swiped = false; far = 0; downAt = millis(); downX = fingerX = tx; downY = fingerY = ty; if (settings) redraw = true; }
    if (millis() - downAt < 30) { downX = fingerX = tx; downY = fingerY = ty; }   // the very first reading can be wrong
    if (viewId >= 0 && !held && !swiped) {                      // swipes work on photos
      if (abs(tx - downX) > 40) far++; else far = 0;
      if (far >= 2) { swiped = true; swipe = tx < downX ? 1 : -1; }   // twice in a row, so it's not a wrong reading
    }
    bool slider = setPage == P_LIGHT && settings && downY > 56 && downY < 134;    // here the finger moves the slider
    if (viewId < 0 && !isOpen && !swiped && !held && !slider) {                    // up and down: the settings
      int dy = ty - downY;
      if (abs(dy) > 45 && abs(dy) > abs(tx - downX)) far++; else far = 0;
      if (far >= 2) { swiped = true; pull = dy > 0 ? 1 : -1; }
    }
    if (slider && setE >= 1) {
      lightUser = constrain((tx - 46) * 235 / 228 + 20, 20, 255);
      if (abs(lightUser - dayLight) > 2) { setLight(lightUser); redraw = true; }
    }
    fingerDown = !swiped;
    if (!settings && !swiped && abs(ty - downY) < 30 && viewId < 0 && !held && millis() - downAt > 600) { held = true; hold = true; }
  } else if (down && millis() - lastTouch > 60) {               // finger lifted
    down = fingerDown = false;
    Serial.printf("touch at x=%d y=%d\n", (int)downX, (int)downY);
    if (!held && !swiped) tap = true;
    if (settings) redraw = true;
    if (settings && setPage == P_LIGHT && lightUser) prefs.putInt("light", lightUser);   // remember her choice
  }
  if (pull == 1 && !settings) { showSettings(true); settings = true; }
  if (hold && (isOpen || photoCount == 0)) { hold = false; tap = true; }   // nothing to hold for here

  // ----- photos -----
  if (viewId >= 0) {
    int k = findPhoto(viewId), n = photoCount;
    if (tap || swipe) photoSince = millis();
    if ((tap && downX > 250) || k < 0 || millis() - photoSince > 300000) {      // the x, removed by Ihor, or 5 minutes
      viewId = -1;
      fadeLight(dayLight, 0);
      drawHeart(0, lerpf(1.0f, 0.36f, openE));                  // the photos used the heart's memory: draw it again
      drawScreen();
      fadeLight(0, dayLight);
      openedAt = millis();
      redraw = true;
      return;
    }
    if (swipe) turnPhoto(k, k + swipe >= 0 && k + swipe < n ? k + swipe : -1, swipe);
    else if (n > 1 && (tap || millis() - photoAt > 12000)) turnPhoto(k, (k + 1) % n, 1);   // a tap, or by itself after 12 s
    else { delay(5); return; }
    photoAt = millis();
    if (!readTouch(tx, ty)) down = false;                  // finger lifted while the photo was moving
    return;
  }
  if (hold) {
    openPhotos(photoIds[0]);
    photoAt = photoSince = millis();
    return;
  }

  // ----- taps -----
  if (tap && !settings) {
    lastTap = millis();
    if (isOpen) {
      openedAt = millis();
      if (openE < 1) { }                                        // still opening: ignore
      else if (pageNext < pageLen) { pageStart = pageNext; loadPage(); redraw = true; }   // the rest of a long message
      else if (pagePhoto >= 0) {                                // "See photo"
        int id = pagePhoto;
        String text = loadMsg(qPos);                            // seen: from now on it is a normal message
        storeMsg(qPos, text.substring(text.indexOf(PHOTO_END) + 1));
        saveQueue();
        loadPage();
        redraw = true;
        if (findPhoto(id) >= 0) { openPhotos(id); photoAt = photoSince = millis(); return; }
      }
      else if (hasNext) { qPos++; pageStart = 0; loadPage(); redraw = true; }             // the next message
      else if (downX > 160) {                                   // the heart button (right half)
        if (!loveSent) { loveSent = true; sendLove = true; startRain(4); redraw = true; }
      }
      else close = true;
    } else if (openE <= 0 && miniAt(fingerX, fingerY) >= 0) {
      openReason(miniId[miniAt(fingerX, fingerY)]);   // she tapped a small heart
      return;
    } else if (qCount > 0) {                // open the first message
      isOpen = true;
      loveSent = false;
      qPos = 0; pageStart = 0;
      loadPage();
      animFrom = openE; animStart = openedAt = millis();
      readNotify = true;                    // tell Ihor she has read it
    } else {
      sendHeart = true;                     // nothing to read: "Aliska is thinking of you"
      startRain(4);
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
    setLight(lightUser ? lightUser : autoLight(minuteOfDay));
    if (specialToday && !isOpen && !settings && (minuteOfDay % 5 == 0 || newDay)) startRain(10);      // special day: hearts every 5 minutes
    newDay = false;
    redraw = true;
  }

  // ----- settings -----
  static uint32_t rainAt = 0, usedAt = 0, stepAt = 0, tick = 0;
  if (settings) {
    uint32_t ms = millis();
    if (down || tap || pull) usedAt = ms;
    if (pull == 1) usedAt = ms;
    if (alertOn) {                                              // time's up: the light pulses and hearts fall
      tft.setBrightness(150 + 100 * sinf((ms - alertAt) * 0.006f));
      moveRain((ms - rainAt) / 1000.0f);
      rainAt = ms;
      redraw = true;
      if (tap || pull || ms - alertAt > 60000) {
        alertOn = raining = false;
        timerLeft = timerSet * 1000;
        setLight(dayLight);
        showSettings(false);
        setPage = P_TIMER;                                      // keep this page while it slides away
      }
    } else if (tap && setOpen && setE >= 1) {
      if (settingsTap(minuteOfDay)) {                           // the Photos tile
        openPhotos(photoIds[0]);
        photoAt = photoSince = millis();
        return;
      }
      redraw = true;
    } else if (pull == -1 && setOpen) {
      int page = setPage;
      showSettings(false);
      setPage = page;
    }
    // holding + or - on the timer page: faster and faster
    if (down && !swiped && setPage == P_TIMER && setE >= 1 && !alertOn && fingerY > 60 && fingerY < 150 && (fingerX < 68 || fingerX > 252)
        && ms - downAt > 500 && ms - stepAt > 130) {
      stepAt = ms;
      held = true;                                              // so lifting the finger is not one more tap
      int step = ms - downAt > 2500 ? 5 : 1;
      changeTimer(fingerX < 68 ? -step : step);
      redraw = true;
    }
    if (setOpen && !alertOn && ms - usedAt > 120000 && setPage != P_WATCH && setPage != P_TIMER) showSettings(false);   // forgotten

    float target = setOpen ? 1 : 0;
    if (setE != target) {
      float t = clamp01((ms - setAt) / 380.0f);
      setE = t >= 1 ? target : lerpf(setFrom, target, 1 - (1 - t) * (1 - t) * (1 - t));
      redraw = true;
      if (setE <= 0) setPage = P_TILES;
    }
    uint32_t now10 = ms / (setPage == P_WATCH && watchRun ? 100 : 500);      // moving numbers: draw them again
    if (now10 != tick) { tick = now10; if (watchRun || timerRun || setPage == P_WIFI) redraw = true; }
    if (redraw) { redraw = setE <= 0; drawScreen(); }
    else delay(5);
    return;
  }

  // ----- animation: starts slowly, speeds up, stops softly -----
  float target = isOpen ? 1 : 0;
  if (openE != target) {
    float t = clamp01((millis() - animStart) / 700.0f);
    float k = t < 0.5f ? 4 * t * t * t : 1 - powf(2 - 2 * t, 3) / 2;
    openE = t >= 1 ? target : lerpf(animFrom, target, k);
    redraw = true;
  }

  // ----- the countdown: 5 minutes every 2 hours, and all day on the day of the meeting -----
  bool turnMeet = meetStr[0] && (meetToday || (now.tm_hour % 2 == 0 && now.tm_min < 5)
                                 || (previewAt && millis() - previewAt < 60000));     // and 1 minute after /meet or /day
  if (turnMeet != showMeet) { showMeet = turnMeet; redraw = true; }

  // ----- draw -----
  static float turn = 0;                    // 0..1 = half a circle
  static uint32_t lastDraw = 0;
  static int lastFrame = -1;
  uint32_t ms = millis();
  bool tapped = lastTap && ms - lastTap < 1200 && !isOpen;
  turn += (ms - lastDraw) / 1000.0f * (tapped ? 1.6f : 0.35f);   // spins faster for a moment after a tap
  turn -= floorf(turn);
  moveRain((ms - lastDraw) / 1000.0f);
  static bool wasRaining = false;
  if (raining || wasRaining) redraw = true; // the whole screen moves (and one last time to clean up)
  wasRaining = raining;
  lastDraw = ms;
  static uint32_t lastSecond = 0;
  if ((timerRun || watchRun) && ms / 1000 != lastSecond) { lastSecond = ms / 1000; redraw = true; }   // the small label
  int frame = (int)(turn * HEART_FRAMES) % HEART_FRAMES;
  if (frame == lastFrame && !redraw) { delay(2); return; }       // same picture: nothing to do
  lastFrame = frame;
  uint32_t t0 = micros();
  drawHeart(frame, lerpf(1.0f, 0.36f, openE));
  heartUs = micros() - t0;
  heartCount = heartCount + 1;
  if (redraw) { redraw = false; drawScreen(); }
  else {
    drawHeartOnly();
    if (openE <= 0) drawMinisOnly();
  }
}
