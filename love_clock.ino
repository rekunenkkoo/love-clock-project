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
// Every text is here twice: Ukrainian and English
volatile bool english = false;    // the language of the clock: she chooses it at the first start
volatile int LOOK = 3;            // the design: 0 = Night, 2 = Night colourful, 3 = Glass, 1 = Day. /design changes it
#define lang(ukrainian, inEnglish) (english ? (inEnglish) : (ukrainian))

struct Intro { const char* text; int emoji; const char* en; };
const Intro INTRO[] = {
  {"Привіт, Аліско!", 0, "Hi, Aliska!"},
  {"Ігор зробив мене\nспеціально для тебе", 1, "Ihor made me\nespecially for you"},
  {"Він просив мене\nпереказати, що...", 2, "He asked me\nto tell you that..."},
  {"Він тебе неймовірно\nсильно любить", 3, "He loves you\nso incredibly much"},
  {"А також дуже сильно\nпишається тобою", 4, "And he is very,\nvery proud of you"},
  {"Це ваше перше\nРіздво разом", 5, "This is your first\nChristmas together"},
  {"Тепер я буду\nтвоїм помічником", 6, "From now on I will\nbe your helper"},
  {"Тож приємно\nпознайомитись!", 7, "So, nice\nto meet you!"},
};
// Special days: day, month, text (the 22nd of every month is made in updateTexts)
struct Special { int day, month; const char *text, *en; };
const Special SPECIAL[] = {
  {24, 12, "З Різдвом, Аліско ❤", "Merry Christmas, Aliska ❤"},
  {25, 12, "З Різдвом, Аліско ❤", "Merry Christmas, Aliska ❤"},
  { 1,  1, "З Новим роком, Аліско ❤", "Happy New Year, Aliska ❤"},
  {13,  1, "З Днем народження, Аліско ❤", "Happy Birthday, Aliska ❤"},
  {14,  2, "З Днем закоханих, Аліско ❤", "Happy Valentine's Day ❤"},
  { 8,  3, "З 8 Березня, Аліско ❤", "Happy Women's Day, Aliska ❤"},
};
// Her quick answers (she swipes up): the text on the button, and what Ihor gets in Telegram
struct Say { const char *text, *message, *en, *messageEn; };
const Say SAY[] = {
  {"Люблю тебе",    "Аліска: Люблю тебе ❤️", "I love you", "Aliska: I love you ❤️"},
  {"Сумую",         "Аліска: Сумую за тобою 🥺", "I miss you", "Aliska: I miss you 🥺"},
  {"Обійми мене",   "Аліска: Обійми мене 🤗", "Hug me", "Aliska: Hug me 🤗"},
  {"Подзвони мені", "Аліска: Подзвони мені 📞", "Call me", "Aliska: Call me 📞"},
  {"Я вже вдома",   "Аліска: Я вже вдома 🏠", "I'm home", "Aliska: I'm home 🏠"},
  {"Добраніч",      "Аліска: Добраніч 🌙", "Good night", "Aliska: Good night 🌙"},
};
// Letters: "Відкрий, коли..." and 4 envelopes. Ihor writes the letters in Telegram: /letters
const char* const LETTERS[4] = {"сумно", "сумуєш за мною", "не спиться", "злишся на мене"};
const char* const LETTERS_EN[4] = {"you're sad", "you miss me", "you can't sleep", "you're mad at me"};
// =============================================

// Kyiv time with automatic summer/winter switch
const char* TZ_KYIV   = "EET-2EEST,M3.5.0/3,M10.5.0/4";
const char* TZ_WARSAW = "CET-1CEST,M3.5.0,M10.5.0/3";

Preferences prefs;      // permanent storage (survives power cuts)
WiFiManager wm;         // the setup portal
String tzChoice;        // "auto", "kyiv" or "warsaw"

const char tzHtmlEn[] =
  "<p><b>Time zone:</b></p>"
  "<input type='radio' name='tz' value='auto' checked> Automatic<br>"
  "<input type='radio' name='tz' value='kyiv'> Kyiv<br>"
  "<input type='radio' name='tz' value='warsaw'> Warsaw";
const char tzHtml[] =
  "<p><b>Часовий пояс:</b></p>"
  "<input type='radio' name='tz' value='auto' checked> Автоматично<br>"
  "<input type='radio' name='tz' value='kyiv'> Київ<br>"
  "<input type='radio' name='tz' value='warsaw'> Варшава";
WiFiManagerParameter tzParam(tzHtml), tzParamEn(tzHtmlEn);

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

// The touch chip is not restarted together with the clock. It tells about a finger (wire 36) only after the command "sleep",
// so when a restart cuts it off in the middle of a command, the screen does not feel anything until the power is off for a
// moment. That is why we say "sleep" at the start and then again and again.
void calmTouch() {
  uint8_t d[6] = {0, 0, 0, 0x90, 0, 0x80};                       // zeros finish the old command; one normal measurement; sleep
  lgfx::spi::beginTransaction(SPI3_HOST, 1000000, 0);
  lgfx::gpio_lo(33);
  lgfx::spi::readBytes(SPI3_HOST, d, sizeof(d));
  lgfx::gpio_hi(33);
  lgfx::spi::endTransaction(SPI3_HOST);
  delayMicroseconds(300);                                        // the wire needs a moment
}

// ----- from the numbers of the touch chip to the place on the screen -----
// The glass of this board is not exact: its left and right side do not even agree about what is level. So we use a formula
// with 6 numbers for x and 6 for y. /touch finds them: Ihor touches 20 crosses, and the clock calculates (see calibrateTouch).
const float TOUCH_MAP[12] = {162.57f, 0.25f, 145.22f, 3.31f, -2.08f, -0.03f,   87.53f, 134.14f, -8.62f, 8.40f, 12.24f, 3.16f};   // our first board
float touchMap[12];
void touchTerms(float a, float b, float* t) {                    // a = up-down, b = left-right, 0..4095
  float u = (a - 2900) / 1000, v = (b - 2050) / 1650;
  t[0] = 1; t[1] = u; t[2] = v; t[3] = u * v; t[4] = u * u; t[5] = v * v;
}

// Ask the chip. The library is made for buttons: after every single measurement it switches between left-right, up-down and
// pressure. When the finger presses lightly, a bit of the previous measurement stays in the next one, and then lines lean and
// shake. So we ask the chip ourselves: 12 times the same, and only the last 6 count.
float fingerSoft = 0;             // how softly she presses: 2 = hard, 10 = normal, 50 = very softly
float rawA = 0, rawB = 0, rawZ1 = 0, rawZ2 = 0;        // the last numbers of the chip
bool readRaw(float& a, float& b) {
  if (lgfx::gpio_in(36)) return false;                           // the chip pulls this wire down as long as somebody touches the glass
  const int N = 10, Z = 5;                                       // so many times each. The first ones don't count
  uint8_t d[(N * 2 + Z * 2) * 2 + 1] = {};
  for (int k = 0; k < N; k++) { d[k * 2] = 0x91; d[(N + k) * 2] = 0xD1; }            // the commands of the chip: the two directions...
  for (int k = 0; k < Z; k++) { d[(N * 2 + k) * 2] = 0xB1; d[(N * 2 + Z + k) * 2] = 0xC1; }        // ...and two for the pressure
  d[sizeof(d) - 1] = 0x80;                                       // sleep
  lgfx::spi::beginTransaction(SPI3_HOST, 1000000, 0);
  lgfx::gpio_lo(33);
  lgfx::spi::readBytes(SPI3_HOST, d, sizeof(d));
  lgfx::gpio_hi(33);
  lgfx::spi::endTransaction(SPI3_HOST);
  auto average = [&](int first, int n) {                         // of n numbers, without the smallest and the biggest
    int sum = 0, lo = 9999, hi = 0;
    for (int k = first; k < first + n; k++) {
      int v = (d[k * 2 + 1] << 8 | d[k * 2 + 2]) >> 3 & 0xFFF;
      sum += v; lo = min(lo, v); hi = max(hi, v);
    }
    return (sum - lo - hi) / (n - 2.0f);
  };
  b = average(N - 6, 6);
  a = average(N * 2 - 6, 6);
  rawA = a; rawB = b;
  rawZ1 = average(N * 2 + 1, Z - 1);
  rawZ2 = average(N * 2 + Z + 1, Z - 1);
  // The pressure is measured through the glass, and from one corner the way is 3 times longer than from the other: the same
  // finger gives 1400 at the bottom left and 600 at the top right. So we take this way out: what stays is only the finger.
  float press = 4095 + rawZ1 - rawZ2, way = a / 4096 + 1 - b / 4096;
  fingerSoft = press > 1 ? way * (4095 / press - 1) : 999;
  return fingerSoft < 60 && a > 128 && a < 3968 && b > 128 && b < 3968;
}

// where is the finger on the screen?
bool readFinger(float& x, float& y) {
  float a, b, t[6];
  if (!readRaw(a, b)) return false;
  touchTerms(a, b, t);
  x = y = 0;
  for (int k = 0; k < 6; k++) { x += touchMap[k] * t[k]; y += touchMap[6 + k] * t[k]; }
  return true;
}
bool readTouch(int32_t& x, int32_t& y) {                         // the same for the buttons: whole pixels
  float fx, fy;
  if (!readFinger(fx, fy)) return false;
  x = constrain((long)(fx + 0.5f), 0L, 319L);
  y = constrain((long)(fy + 0.5f), 0L, 239L);
  return true;
}

// Which 6 numbers fit best? (least squares: the sum of all squared mistakes becomes as small as possible)
bool solveTouch(const float (*t)[6], const float* want, const bool* use, int n, float* out) {
  double m[6][7] = {};
  for (int k = 0; k < n; k++) if (use[k])
    for (int i = 0; i < 6; i++) { for (int j = 0; j < 6; j++) m[i][j] += (double)t[k][i] * t[k][j]; m[i][6] += (double)t[k][i] * want[k]; }
  for (int i = 0; i < 6; i++) {
    int best = i;
    for (int j = i + 1; j < 6; j++) if (fabs(m[j][i]) > fabs(m[best][i])) best = j;
    if (fabs(m[best][i]) < 1e-6) return false;
    for (int c = 0; c < 7; c++) std::swap(m[i][c], m[best][c]);
    for (int j = 0; j < 6; j++) if (j != i) { double f = m[j][i] / m[i][i]; for (int c = i; c < 7; c++) m[j][c] -= f * m[i][c]; }
  }
  for (int i = 0; i < 6; i++) out[i] = m[i][6] / m[i][i];
  return true;
}

volatile bool touchAsk = false;   // Telegram task -> loop: show the crosses
volatile int touchDone = 0;       // loop -> Telegram task: 1 = it did not work, otherwise the average mistake in 1/10 of a pixel + 10

// 20 crosses. Every one must be held until it gets green
void calibrateTouch() {
  const int N = 20;
  float t[N][6], X[N], Y[N], a, b;
  bool use[N];
  uint32_t started = millis();
  auto cross = [](int x, int y, uint16_t c) {
    tft.drawWideLine(x - 9, y, x + 9, y, 0.6f, c);
    tft.drawWideLine(x, y - 9, x, y + 9, 0.6f, c);
  };
  tft.fillScreen(TFT_BLACK);
  tft.setFont(&ukFont);
  tft.setTextDatum(middle_center);
  tft.setTextSize(1);
  tft.setTextColor(TFT_WHITE);
  tft.drawString(lang("Торкнись центру хрестика", "Touch the middle of the cross"), 160, 108);
  tft.drawString(lang("і тримай, поки він не зникне", "and hold until it disappears"), 160, 131);
  for (int n = 0; n < N; n++) {
    X[n] = 16 + n % 5 * 72;
    Y[n] = 16 + n / 5 * 69;
    cross(X[n], Y[n], TFT_WHITE);
    double sumA = 0, sumB = 0, sum1 = 0, sum2 = 0;
    int count = 0;
    uint32_t since = 0;
    while (count < 150) {
      if (millis() - started > 240000) { touchDone = 1; return; }          // nobody is there
      if (!readRaw(a, b) || fingerSoft > 25) { since = count = sumA = sumB = sum1 = sum2 = 0; }
      else if (!since) since = millis();
      else if (millis() - since > 250) { sumA += a; sumB += b; sum1 += rawZ1; sum2 += rawZ2; count++; }  // the first moment is not exact
      delay(1);
    }
    a = sumA / count; b = sumB / count;
    touchTerms(a, b, t[n]);
    use[n] = true;
    Serial.printf("cross %d at %d %d: %.1f %.1f %.1f %.1f\n", n + 1, (int)X[n], (int)Y[n], a, b, sum1 / count, sum2 / count);
    cross(X[n], Y[n], TFT_GREEN);
    for (uint32_t away = millis(); millis() - away < 250; delay(2)) if (readRaw(a, b)) away = millis();
    tft.fillRect(X[n] - 12, Y[n] - 12, 25, 25, TFT_BLACK);
  }
  float now[12], error = 0;
  for (int round = 0; round < 4; round++) {                      // up to 3 bad touches are thrown away
    if (!solveTouch(t, X, use, N, now) || !solveTouch(t, Y, use, N, now + 6)) { error = 99; break; }
    int worst = 0, n = 0;
    float most = 0, sum = 0;
    for (int k = 0; k < N; k++) {
      float x = 0, y = 0;
      for (int i = 0; i < 6; i++) { x += now[i] * t[k][i]; y += now[6 + i] * t[k][i]; }
      float e = hypotf(x - X[k], y - Y[k]);
      if (round == 0) Serial.printf("cross %d: off by %.1f %.1f\n", k + 1, x - X[k], y - Y[k]);
      if (use[k]) { sum += e * e; n++; if (e > most) { most = e; worst = k; } }
    }
    error = sqrtf(sum / n);
    if (most < 7 || round == 3) break;
    use[worst] = false;
  }
  Serial.printf("touch: average mistake %.1f pixels. ", error);
  for (int k = 0; k < 12; k++) Serial.printf("%.2f ", now[k]);
  Serial.println();
  if (error < 6) {
    memcpy(touchMap, now, sizeof(touchMap));
    prefs.putBytes("touch", touchMap, sizeof(touchMap));
    touchDone = 10 + error * 10;
  } else touchDone = 1;
}

// The very first screen: which language? /gift makes the clock ask again
void askLanguage() {
  uint16_t dark = tft.color565(24, 4, 18), pink = tft.color565(255, 100, 104), plum = tft.color565(88, 20, 72);
  tft.fillScreen(dark);
  tft.setFont(&ukFont);
  tft.setTextDatum(middle_center);
  tft.setTextSize(1);
  tft.setTextColor(TFT_WHITE);
  tft.drawString("Обери мову", 160, 28);
  tft.setTextColor(pink);
  tft.drawString("Choose your language", 160, 54);
  tft.setTextColor(TFT_WHITE);
  tft.fillSmoothRoundRect(20, 82, 280, 62, 20, plum);
  tft.drawString("Українська", 160, 113);
  tft.fillSmoothRoundRect(20, 158, 280, 62, 20, plum);
  tft.drawString("English", 160, 189);
  uint32_t started = millis();
  int held = 0, choice = -1;
  while (millis() - started < 900000) {                          // nobody answers for 15 minutes: Ukrainian, and ask next time
    int32_t x, y;
    int now = !readTouch(x, y) ? -1 : y > 74 && y < 150 ? 0 : y >= 152 ? 1 : -1;
    held = now >= 0 && now == choice ? held + 1 : 0;
    choice = now;
    if (held > 4) break;                                         // 5 times the same button: this is a real tap
    delay(15);
  }
  if (held <= 4) return;
  english = choice == 1;
  prefs.putInt("lang", choice);
  tft.fillSmoothRoundRect(20, choice ? 158 : 82, 280, 62, 20, pink);
  tft.setTextColor(dark);
  tft.drawString(choice ? "English" : "Українська", 160, choice ? 189 : 113);
  delay(500);
  int32_t x, y;
  while (readTouch(x, y)) delay(20);                             // wait until the finger is up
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
  showMsg(lang("Під'єднай телефон до Wi-Fi", "Connect your phone to Wi-Fi"), "LoveClock-Setup");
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
uint8_t WHITE_C[3] = {255, 255, 255};                    // the colour of the texts: white, or dark in the light design
const uint8_t REAL_WHITE[3] = {255, 255, 255};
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
  memcpy(WHITE_C, REAL_WHITE, 3);
  if (LOOK == 1) {                          // the light design: a pale background, white cards, dark texts
    hsvToRgb(hue + 20, 0.07f, 1.00f, bgC);
    hsvToRgb(hue + 45, 0.24f, 1.00f, btnC);
    hsvToRgb(hue + 10, 0.75f, 0.30f, WHITE_C);
    memcpy(cardC, REAL_WHITE, 3);
  }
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
volatile uint8_t sayNow = 0;      // loop -> Telegram task: her quick answers that wait (bit 0 = SAY[0], bit 1 = SAY[1]...)
volatile bool introNow = false;   // Telegram task -> loop: play the opening now
volatile uint8_t drawings = 0;    // loop -> Telegram task: her drawings that wait in the storage (bit 0 = /d0, 1 = /d1, 2 = /d2)
const char* const EDGE = "----LoveClockDrawing7d93b1c5";       // stands between the parts of a request with a picture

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
void cleanText(char* s, bool keepLines = false) {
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
      *w++ = keepLines && *r == '\n' ? '\n' : ' ';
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

// one of her quick answers: it waits here (and in the permanent storage) until Telegram has it
void sayAdd(int k) {
  portENTER_CRITICAL(&photoLock);                 // both processor cores change this number
  sayNow = sayNow | 1 << k;
  portEXIT_CRITICAL(&photoLock);
  prefs.putInt("say", sayNow);
}
void sayDone(int k) {
  portENTER_CRITICAL(&photoLock);
  sayNow = sayNow & ~(1 << k);
  portEXIT_CRITICAL(&photoLock);
  prefs.putInt("say", sayNow);
}

// send one of her drawings. The file already looks exactly like Telegram wants the whole request (see saveSketch)
void sendDrawing() {
  int k = drawings & 1 ? 0 : drawings & 2 ? 1 : 2, code = 0;
  char path[8];
  snprintf(path, sizeof(path), "/d%d", k);
  File f = LittleFS.open(path, "r");
  if (f && f.size() > 500) {
    String url = String("https://api.telegram.org/bot") + BOT_TOKEN + "/sendPhoto";              // never print this!
    if (!tgHttp.begin(tgClient, url)) return;
    tgHttp.addHeader("Content-Type", String("multipart/form-data; boundary=") + EDGE);
    code = tgHttp.sendRequest("POST", &f, f.size());
    if (code > 0) tgHttp.getString();
    tgHttp.end();
    if (code < 0) tgClient.stop();
  }
  if (f) f.close();
  Serial.printf("drawing sent: %d\n", code);
  if (code != 200 && code != 400 && code != 0) return;           // no connection: try again in 2 seconds
  LittleFS.remove(path);                                         // (400 = Telegram can't read it, so don't try forever)
  portENTER_CRITICAL(&photoLock);
  drawings = drawings & ~(1 << k);
  portEXIT_CRITICAL(&photoLock);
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
  else if (!(sameAlbum && groupText)) deliver(String(PHOTO_MARK) + String(id) + ",1" + String(PHOTO_END) + lang("Я надіслав тобі фото ❤", "I sent you a photo ❤"));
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
    "{\"command\":\"letters\",\"description\":\"Листи «Відкрий, коли...»\"},"
    "{\"command\":\"add_special_day\",\"description\":\"Додати особливий день\"},"
    "{\"command\":\"write_text_to_day\",\"description\":\"Змінити текст особливого дня\"},"
    "{\"command\":\"special_days\",\"description\":\"Усі особливі дні\"},"
    "{\"command\":\"meet\",\"description\":\"Відлік до зустрічі\"},"
    "{\"command\":\"remove_meet\",\"description\":\"Прибрати відлік\"},"
    "{\"command\":\"day\",\"description\":\"Показати інший день на 5 хвилин\"},"
    "{\"command\":\"photos\",\"description\":\"Показати всі фото на годиннику\"},"
    "{\"command\":\"remove\",\"description\":\"Видалити фото\"},"
    "{\"command\":\"design\",\"description\":\"Наступний дизайн сторінок\"},"
    "{\"command\":\"touch\",\"description\":\"Налаштувати дотик (20 хрестиків)\"},"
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

// ---------- letters: "Open when..." ----------
// Ihor writes them in Telegram, the clock keeps them in /l0.txt ... /l3.txt. She sees 4 envelopes and opens the one she needs.
const int LETTER_MAX = 1000;          // so many symbols fit into one letter
volatile uint8_t letterHas = 0;       // bit k = letter k is written
volatile uint8_t letterSeen = 0;      // bit k = she has already opened it
volatile uint8_t letterTell = 0;      // loop -> Telegram task: bit k = she has opened it right now
int askedLetter = -1;                 // Ihor wrote /letter_1: his next message is this letter

String readLetter(int k) {
  char path[16];
  snprintf(path, sizeof(path), "/l%d.txt", k);
  if (!LittleFS.exists(path)) return String();
  File f = LittleFS.open(path, "r");
  String text = f.readString();
  f.close();
  return text;
}

void setLetterBit(volatile uint8_t& bits, int k, bool on) {      // both processor cores change these numbers
  portENTER_CRITICAL(&photoLock);
  bits = on ? bits | 1 << k : bits & ~(1 << k);
  portEXIT_CRITICAL(&photoLock);
}

void loadLetters() {                                             // after a start
  letterSeen = prefs.getInt("lseen", 0);
  for (int k = 0; k < 4; k++) {
    char path[16];
    snprintf(path, sizeof(path), "/l%d.txt", k);
    if (LittleFS.exists(path)) setLetterBit(letterHas, k, true);
  }
}

void listLetters() {
  String all = "💌 Листи «Відкрий, коли...»\n";
  char line[220];
  for (int k = 0; k < 4; k++) {
    bool has = letterHas >> k & 1;
    snprintf(line, sizeof(line), "\n%d. %s – %s\n%s: /letter_%d\n", k + 1, LETTERS[k],
             !has ? "ще немає" : letterSeen >> k & 1 ? "вона вже відкривала" : "запечатаний", has ? "переписати" : "написати", k + 1);
    all += line;
    if (has) { snprintf(line, sizeof(line), "видалити: /remove_letter_%d\n", k + 1); all += line; }
  }
  all += "\nНа годиннику: палець вгору, потім «Листи»";
  tgSend(all.c_str());
}

void askLetter(int k) {
  if (k < 0 || k > 3) { listLetters(); return; }
  String now = readLetter(k);
  if (now.length()) tgSend(("Зараз там написано:\n\n" + now).c_str());
  char reply[240];
  snprintf(reply, sizeof(reply), "✍️ Напиши лист «Відкрий, коли %s» наступним повідомленням (до %d символів)", LETTERS[k], LETTER_MAX);
  tgSend(reply);
  askedLetter = k;
}

void saveLetter(int k, const String& text) {
  char* buf = strdup(text.c_str());
  if (!buf) { tgSend("⚠️ Зараз замало пам'яті. Спробуй ще раз"); return; }
  cleanText(buf, true);
  int letters = 0;
  for (char* c = buf; *c; c++) if ((*c & 0xC0) != 0x80) letters++;       // Ukrainian letters take 2 bytes
  char reply[240], path[16];
  if (letters == 0 || letters > LETTER_MAX) {
    free(buf);
    askedLetter = k;
    snprintf(reply, sizeof(reply), "Потрібно від 1 до %d символів, а тут %d. Напиши ще раз", LETTER_MAX, letters);
    tgSend(reply);
    return;
  }
  snprintf(path, sizeof(path), "/l%d.txt", k);
  File f = LittleFS.open(path, "w");
  bool ok = f && f.print(buf) == strlen(buf);
  if (f) f.close();
  free(buf);
  if (!ok) { tgSend("⚠️ Не вийшло зберегти. Спробуй ще раз"); return; }
  setLetterBit(letterHas, k, true);
  setLetterBit(letterSeen, k, false);                            // a new letter is closed again
  prefs.putInt("lseen", letterSeen);
  snprintf(reply, sizeof(reply), "💌 Запечатано: «Відкрий, коли %s»\n\nУсі листи: /letters", LETTERS[k]);
  tgSend(reply);
}

void removeLetter(int k) {
  if (k < 0 || k > 3 || !(letterHas >> k & 1)) { tgSend("Такого листа немає: /letters"); return; }
  char path[16];
  snprintf(path, sizeof(path), "/l%d.txt", k);
  setLetterBit(letterHas, k, false);
  LittleFS.remove(path);
  tgSend("🗑 Лист видалено");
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
  for (const Special& s : SPECIAL) if (s.day == day && s.month == month) return lang(s.text, s.en);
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
  askedLetter = -1;
  if (c == "/gift") {
    prefs.putBool("intro", true);
    prefs.remove("lang");                     // she chooses the language herself
    tgSend("🎁 Готово. Вимкни годинник: коли його увімкнуть наступного разу, він запитає мову, знайде Wi-Fi і один раз покаже заставку");
  } else if (c == "/intro") {
    introNow = true;
    tgSend("🎬 Показую заставку");
  } else if (c == "/letters" || c == "/letter") {
    listLetters();
  } else if (c.startsWith("/letter_")) {
    askLetter(c.substring(8).toInt() - 1);
  } else if (c.startsWith("/remove_letter_")) {
    removeLetter(c.substring(15).toInt() - 1);
  } else if (c == "/design") {
    LOOK = LOOK == 0 ? 2 : LOOK == 2 ? 3 : LOOK == 3 ? 1 : 0;           // E, F, G, H
    prefs.putInt("look", LOOK);
    daysChanged = true;                       // draw everything again
    tgSend(LOOK == 0 ? "🎨 Дизайн E: спокійний" : LOOK == 2 ? "🎨 Дизайн F: кольоровий" : LOOK == 3 ? "🎨 Дизайн G: скло" : "🎨 Дизайн H: світлий");
  } else if (c == "/touch") {
    touchAsk = true;
    tgSend("🎯 На годиннику будуть 20 хрестиків. Візьми щось тонке і не гостре (кришечку від ручки), торкнись центру кожного і тримай, поки він не зникне");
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
    static char reply[1300];
    snprintf(reply, sizeof(reply), "Просто напиши текст або надішли фото.\n\n/reason – маленьке нагадування\n/reasons – які ще чекають\n/letters – листи «Відкрий, коли...»\n/add_special_day – додати особливий день\n/write_text_to_day – змінити текст дня\n/special_days – усі особливі дні\n/gift – підготувати як подарунок\n"
             "/intro – показати заставку зараз\n/day 13.01 – показати інший день на 5 хвилин\n/meet 02.01 – відлік до зустрічі\n/photos – усі фото, і як їх видалити\n/design – наступний дизайн\n/touch – налаштувати дотик\n\nФото: %d", (int)photoCount);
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
    else if (text.length() && askedLetter >= 0) { int k = askedLetter; askedLetter = -1; saveLetter(k, text); }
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
      if (readNotify && tgSend(lang("👀 Аліска прочитала твоє повідомлення", "👀 Aliska has read your message"))) readNotify = false;
      if (sendHeart && tgSend(lang("Аліска думає про тебе ❤️", "Aliska is thinking of you ❤️"))) sendHeart = false;
      if (sendLove && tgSend(lang("Аліска надіслала тобі сердечко ❤️", "Aliska sent you a heart ❤️"))) sendLove = false;
      if (reasonRead && tgSend(lang("Аліска прочитала твоє маленьке нагадування ❤️", "Aliska has read your little reminder ❤️"))) reasonRead = false;
      for (int k = 0; k < 6; k++)
        if (sayNow & 1 << k && tgSend(lang(SAY[k].message, SAY[k].messageEn))) sayDone(k);
      for (int k = 0; k < 4; k++)
        if (letterTell >> k & 1 && tgSend(((english ? String("💌 Aliska opened your letter: open when ") + LETTERS_EN[k] : String("💌 Аліска відкрила лист «Відкрий, коли ") + LETTERS[k] + "»")).c_str())) setLetterBit(letterTell, k, false);
      if (drawings) sendDrawing();
      if (touchDone) {
        char text[240];
        if (touchDone == 1) snprintf(text, sizeof(text), "⚠️ Не вийшло. Візьми щось тонке, торкайся точно центру і спробуй ще раз: /touch");
        else snprintf(text, sizeof(text), "✅ Дотик налаштовано. Середня похибка: %d.%d пікселя", (touchDone - 10) / 10, (touchDone - 10) % 10);
        if (tgSend(text)) touchDone = 0;
      }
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

// cut a text into lines, word by word, starting at pos. Returns where the next page starts
int cutLines(const String& text, int pos, int W, int most, String* out, int& n) {
  int len = text.length();
  strip.setFont(&ukFont);
  strip.setTextSize(1);
  n = 0;
  while (n < most) {
    while (pos < len && text[pos] == ' ') pos++;
    if (pos >= len) break;
    String line;
    while (pos < len && text[pos] != '\n') {
      int sp = pos;
      while (sp < len && text[sp] != ' ' && text[sp] != '\n') sp++;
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
    if (pos < len && text[pos] == '\n') pos++;          // in letters: he started a new line here
    out[n++] = line;
  }
  return pos;
}

// fill the card: up to 4 lines, starting at pageStart
void loadPage() {
  String text = loadMsg(qPos);
  pagePhoto = -1;
  if (text[0] == PHOTO_MARK) {              // mark, number, end, text
    int end = text.indexOf(PHOTO_END);
    if (end > 0) pagePhoto = text.substring(1, end).toInt();
    text = text.substring(end > 0 ? end + 1 : 2);
  }
  pageNext = cutLines(text, pageStart, 268, 4, pageLine, pageLines);
  pageLen = text.length();
  hasNext = pageNext < pageLen || qPos + 1 < qCount;
  if (qCount > 1) snprintf(countStr, sizeof(countStr), "%d/%d", qPos + 1, qCount);
  else countStr[0] = 0;
}

// the letter she reads now
int letterOpen = -1, letterNext = 0, letterLines = 0;
String letterText, letterLine[6];
void turnLetter() {                       // the next page
  while (letterNext < (int)letterText.length() && letterText[letterNext] == '\n') letterNext++;      // no empty lines at the top
  letterNext = cutLines(letterText, letterNext, 276, 6, letterLine, letterLines);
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
char noteStr[64];                 // a short message in place of the counter
uint32_t noteAt = 0;              // since when it is there, 0 = no message
bool miniSeen(int m) { return miniId[m] >= 0 && !(noteAt && miniPlace[m] % 4 == 3); }        // the bottom ones make room for it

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
    if ((meetDay || english) && miniPlace[m] % 4 == 3) alive = false;         // the bottom places are for the countdown text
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
    do place = random(0, 8); while ((taken >> place & 1) || ((meetDay || english) && place % 4 == 3));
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
    if (!miniSeen(m)) continue;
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
    if (!miniSeen(m)) continue;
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

// ---------- settings: she swipes down to open them. Quick answers: she swipes up ----------
const int P_TILES = 0, P_TIMER = 1, P_WATCH = 2, P_LIGHT = 3, P_WIFI = 4;
const int P_SAY = 5, P_LETTERS = 6, P_LETTER = 7;                // these come from below: quick answers, envelopes, one letter
int setPage = P_TILES;
bool setOpen = false;             // open (or opening)
float setE = 0;                   // 0 = hidden above the screen, 1 = covers the whole screen
bool timerRun = false, watchRun = false, alertOn = false, wifiSure = false;
int timerSet = 5 * 60;            // the timer is set to this many seconds
int timerUnit = 1;                // what + and - change: 0 = hours, 1 = minutes, 2 = seconds
int32_t timerLeft = 5 * 60000;    // milliseconds left while it is paused
uint32_t timerDue = 0, watchStart = 0, watchSum = 0;
int sayLit = -1;                  // the quick answer she has just tapped: it lights up for a moment
uint32_t sayAt = 0;               // when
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
  name = lang("Варшава", "Warsaw");
  if (clockOffset() == offset) { name = lang("Львів", "Lviv"); offset += 3600; }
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
    case 7:                                                      // an envelope
      strip.fillSmoothRoundRect(x - 13, y - 9, 26, 18, 3, c);
      strip.drawWideLine(x - 11, y - 7, x, y + 2, 0.8f, bg);
      strip.drawWideLine(x + 11, y - 7, x, y + 2, 0.8f, bg);
      break;
    case 6:                                                      // a pencil
      strip.drawWideLine(x - 4, y + 4, x + 6, y - 6, 3.4f, c);
      strip.drawWideLine(x - 10, y + 10, x - 6, y + 6, 1.2f, c);
      strip.drawWideLine(x + 1, y - 5, x + 5, y - 1, 0.8f, bg);
      break;
  }
}

// ----- the look of all pages. The colours of the clock change slowly during the day, and the pages always follow them -----
uint8_t PAPER[3], CARD[3], INK[3], ROSE[3], PINK[3], ON[3];      // background, tiles, text, the strong colour, behind the icons, text on the strong colour
const uint8_t SHEET[3] = {255, 240, 232}, SHEET_INK[3] = {74, 20, 58}, SHEET_ROSE[3] = {176, 40, 110};     // a letter is always paper
const uint8_t ICONS[6][3] = {{255, 140, 50}, {255, 84, 112}, {98, 112, 255}, {240, 170, 40}, {40, 180, 130}, {50, 150, 250}};      // photos, timer, stopwatch, light, city, Wi-Fi
const uint8_t SAY_C[6][3] = {{255, 84, 112}, {50, 150, 250}, {255, 140, 50}, {40, 180, 130}, {240, 170, 40}, {140, 92, 240}};      // one for every quick answer
const uint8_t VIOLET[3] = {140, 92, 240};
void mix(uint8_t* to, const uint8_t* a, const uint8_t* b, float t) { for (int k = 0; k < 3; k++) to[k] = a[k] + (b[k] - a[k]) * t; }
void takeColours() {
  if (LOOK == 1) {
    const uint8_t white[3] = {255, 255, 255}, black[3] = {0, 0, 0};
    memcpy(PAPER, bgC, 3); memcpy(CARD, white, 3); memcpy(ON, white, 3);
    mix(INK, botC, black, 0.55f); mix(ROSE, botC, white, 0.08f); mix(PINK, white, topC, 0.38f);
    return;
  }
  const uint8_t white[3] = {255, 255, 255};
  memcpy(PAPER, bgC, 3);
  memcpy(INK, white, 3);
  mix(CARD, bgC, cardC, 0.75f);
  mix(ROSE, topC, white, 0.12f);
  mix(PINK, cardC, topC, 0.28f);
  memcpy(ON, bgC, 3);
}

// tiny pictures for the quick answers, in the order of SAY
void sayIcon(int kind, int x, int y, uint16_t c, uint16_t bg) {
  switch (kind) {
    case 0: flatHeart(strip, x, y - 1, 6, c); break;
    case 1: strip.fillSmoothCircle(x, y + 2, 5, c); strip.fillTriangle(x - 4, y, x + 4, y, x, y - 8, c); break;               // a tear
    case 2: flatHeart(strip, x - 3, y - 3, 4, c); flatHeart(strip, x + 4, y + 2, 4, c); break;                              // two hearts
    case 3: strip.fillSmoothRoundRect(x - 5, y - 8, 11, 17, 3, c); strip.fillRect(x - 3, y - 5, 7, 10, bg); break;          // a phone
    case 4: strip.fillTriangle(x - 8, y, x + 8, y, x, y - 8, c); strip.fillRect(x - 5, y, 11, 7, c); strip.fillRect(x - 1, y + 2, 3, 5, bg); break;     // a house
    case 5: strip.fillSmoothCircle(x, y, 7, c); strip.fillSmoothCircle(x + 4, y - 3, 6, bg); break;                          // the moon
  }
}

void label(const char* text, int x, int y, uint16_t c) {
  strip.setTextColor(c);
  strip.drawString(text, x, y);
}

// a white (or, on = true, a pink) card. It gets darker while the finger is on it. Returns its colour, or -1 if it is not in this strip
int32_t card(int x, int y, int w, int h, bool on, int oy) {
  if (y + oy > STRIP_H || y + h + oy < 0) return -1;
  uint16_t c = blend(on ? ROSE : CARD, INK, fingerDown && inside(x, y, w, h) ? 0.18f : 0);
  strip.fillSmoothRoundRect(x, y + oy, w, h, 15, LOOK == 3 && !on ? rgb(ROSE) : c);
  if (LOOK == 3 && !on) strip.fillSmoothRoundRect(x + 1, y + 1 + oy, w - 2, h - 2, 14, c = blend(PAPER, ROSE, fingerDown && inside(x, y, w, h) ? 0.3f : 0.06f));
  return c;
}
// a big plate behind the numbers
void plate(int x, int y, int w, int h, int r, int oy) {
  if (y + oy > STRIP_H || y + h + oy < 0) return;
  strip.fillSmoothRoundRect(x, y + oy, w, h, r, rgb(LOOK == 3 ? ROSE : CARD));
  if (LOOK == 3) strip.fillSmoothRoundRect(x + 1, y + 1 + oy, w - 2, h - 2, r - 1, blend(PAPER, ROSE, 0.06f));
}
// strong = the main button of the page
void button(const char* text, int x, int y, int w, int h, bool strong, int oy) {
  if (card(x, y, w, h, strong, oy) >= 0) label(text, x + w / 2, y + h / 2 + oy, rgb(strong ? ON : INK));
}

// big digits, each in its own place, so that they don't jump from side to side
void bigDigits(const char* text, int cx, int y, int digit, int colon) {
  float width = 0;
  for (const char* p = text; *p; p++) width += *p == ':' || *p == '.' ? colon : digit;
  float x = cx - width / 2;
  strip.setFont(&fonts::Orbitron_Light_32);
  strip.setTextSize(1);
  strip.setTextColor(rgb(INK));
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
  takeColours();
  uint16_t bg = rgb(PAPER), ink = rgb(INK), rose = rgb(ROSE), pink = rgb(PINK), on_ = rgb(ON);
  char t[80];
  strip.fillRect(0, oy, 320, 240, bg);
  strip.setFont(&ukFont);
  strip.setTextSize(1);
  strip.setTextDatum(middle_center);
  auto cross = [&](int y) {
    strip.drawWideLine(293, y - 5 + oy, 304, y + 6 + oy, 1.2f, rose);
    strip.drawWideLine(304, y - 5 + oy, 293, y + 6 + oy, 1.2f, rose);
  };
  auto back = [&](const char* title, int x) {
    strip.drawWideLine(16, 20 + oy, 9, 27 + oy, 1.4f, rose);
    strip.drawWideLine(9, 27 + oy, 16, 34 + oy, 1.4f, rose);
    label(lang("Назад", "Back"), 51, 27 + oy, rose);
    label(title, x, 27 + oy, ink);
  };

  if (setPage == P_SAY) {                                        // quick answers
    label(lang("Сказати Ігорю", "Tell Ihor"), 160, 18 + oy, ink);
    cross(17);
    for (int k = 0; k < 6; k++) {
      int x = k % 2 ? 154 : 6, w = k % 2 ? 160 : 142, y = 36 + k / 2 * 49;
      bool on = k == sayLit;
      if (card(x, y, w, 44, on, oy) < 0) continue;               // not in this strip
      uint16_t back = LOOK == 2 ? rgb(SAY_C[k]) : pink;
      strip.fillSmoothRoundRect(x + 6, y + 8 + oy, 28, 28, 9, back);
      sayIcon(k, x + 20, y + 22 + oy, LOOK == 2 ? TFT_WHITE : rose, back);
      strip.setFont(&smallFont);
      label(lang(SAY[k].text, SAY[k].en), x + 35 + (w - 37) / 2, y + 22 + oy, on ? on_ : ink);
      strip.setFont(&ukFont);
    }
    bool two = letterHas;                                        // is there a letter? Then two buttons
    if (card(6, 185, two ? 151 : 308, 49, true, oy) >= 0) {
      uint16_t left = LOOK == 2 ? rgb(SAY_C[0]) : rose, right = LOOK == 2 ? rgb(VIOLET) : rose, txt = LOOK == 2 ? TFT_WHITE : on_;
      if (LOOK == 2) strip.fillSmoothRoundRect(6, 185 + oy, two ? 151 : 308, 49, 15, left);
      icon(6, two ? 34 : english ? 86 : 100, 209 + oy, txt, left);
      label(two ? lang("Малюнок", "Drawing") : lang("Намалювати", "Draw something"), two ? 95 : english ? 180 : 176, 209 + oy, txt);
      if (two) {
        card(163, 185, 151, 49, true, oy);
        if (LOOK == 2) strip.fillSmoothRoundRect(163, 185 + oy, 151, 49, 15, right);
        icon(7, 200, 209 + oy, txt, right);
        label(lang("Листи", "Letters"), 253, 209 + oy, txt);
      }
    }
    return;
  }
  if (setPage == P_LETTERS) {                                    // 4 envelopes
    back(lang("Відкрий, коли...", "Open when..."), 190);
    for (int k = 0; k < 4; k++) {
      int x = 6 + k % 2 * 157, y = 48 + k / 2 * 94, cx = x + 75, cy = y + 35 + oy;
      if (y + oy > STRIP_H || y + 88 + oy < 0) continue;         // not in this strip
      const char* name = english ? LETTERS_EN[k] : LETTERS[k];
      bool has = letterHas >> k & 1, seen = letterSeen >> k & 1;
      if (has) card(x, y, 151, 88, false, oy);
      else strip.fillSmoothRoundRect(x, y + oy, 151, 88, 15, blend(PAPER, CARD, 0.45f));
      uint16_t paper = has ? rgb(LOOK == 1 ? PINK : SHEET) : blend(PAPER, SHEET, LOOK == 1 ? 0.6f : 0.25f), line = has ? blend(SHEET, SHEET_ROSE, 0.55f) : blend(PAPER, SHEET, 0.1f);
      if (has && seen) {                                         // opened: the flap is up, a sheet looks out
        strip.fillTriangle(cx - 24, cy - 10, cx + 24, cy - 10, cx, cy - 27, blend(SHEET, SHEET_ROSE, 0.35f));
        strip.fillSmoothRoundRect(cx - 18, cy - 20, 36, 26, 2, TFT_WHITE);
        flatHeart(strip, cx, cy - 13, 4, rgb(MINI_C));
      }
      strip.fillSmoothRoundRect(cx - 24, cy - 12, 48, 32, 5, paper);
      strip.drawWideLine(cx - 22, cy - 9, cx, cy + 6, 0.9f, line);
      strip.drawWideLine(cx + 22, cy - 9, cx, cy + 6, 0.9f, line);
      if (has && !seen) strip.fillSmoothCircle(cx, cy + 5, 5, rgb(MINI_C));          // the seal
      if (strip.textWidth(name) > 136) strip.setFont(&smallFont);
      label(name, cx, y + 70 + oy, has ? ink : blend(PAPER, INK, 0.4f));
      strip.setFont(&ukFont);
    }
    return;
  }
  if (setPage == P_LETTER) {                                     // a sheet of paper
    strip.fillSmoothRoundRect(6, 6 + oy, 308, 180, 12, LOOK == 1 ? rgb(CARD) : rgb(SHEET));
    strip.setFont(&smallFont);
    snprintf(t, sizeof(t), lang("Відкрий, коли %s", "Open when %s"), english ? LETTERS_EN[letterOpen] : LETTERS[letterOpen]);
    label(t, 160, 21 + oy, rgb(SHEET_ROSE));
    strip.setFont(&ukFont);
    strip.setTextDatum(middle_left);
    for (int k = 0; k < letterLines; k++) label(letterLine[k].c_str(), 22, 45 + (6 - letterLines) * 12 + k * 24 + oy, rgb(SHEET_INK));
    strip.setTextDatum(middle_center);
    button(letterNext < (int)letterText.length() ? lang("Далі", "Next") : lang("Закрити", "Close"), 6, 192, 308, 42, true, oy);
    return;
  }
  if (setPage == P_TILES) {
    label(lang("Налаштування", "Settings"), 160, 16 + oy, ink);
    cross(15);
    strip.setFont(&smallFont);
    if (oy > -40) strip.fillSmoothRoundRect(6, 4 + oy, 46, 24, 12, pink);            // the language: a tap changes it
    label(english ? "EN" : "УКР", 29, 16 + oy, rose);
    const char* city;
    char cityTime[8];
    otherCity(city, cityTime, sizeof(cityTime));
    const char* names[6] = {lang("Фото", "Photos"), lang("Таймер", "Timer"), lang("Секундомір", "Stopwatch"), lang("Яскравість", "Brightness"), city, "Wi-Fi"};
    for (int k = 0; k < 6; k++) {
      int x = 6 + k % 3 * 104, y = 32 + k / 3 * 103;
      if (y + oy > STRIP_H || y + 103 + oy < 0) continue;        // not in this strip
      bool on = (k == 1 && timerRun) || (k == 2 && watchRun);    // working right now: a ring around the icon
      uint16_t back = blend(ICONS[k], PAPER, fingerDown && inside(x, y, 100, 100) ? 0.35f : 0);
      if (on) { strip.fillSmoothRoundRect(x + 18, y - 3 + oy, 64, 62, 20, ink); strip.fillSmoothRoundRect(x + 20, y - 1 + oy, 60, 58, 18, bg); }
      strip.fillSmoothRoundRect(x + 22, y + 1 + oy, 56, 54, 17, LOOK == 3 ? rose : back);
      if (LOOK == 3) strip.fillSmoothRoundRect(x + 23, y + 2 + oy, 54, 52, 16, back = blend(PAPER, ICONS[k], 0.25f));
      icon(k, x + 50, y + 28 + oy, TFT_WHITE, back);
      label(names[k], x + 50, y + 68 + oy, ink);
      if (k == 0) snprintf(t, sizeof(t), photoCount ? "%d" : lang("ще немає", "none yet"), (int)photoCount);
      if (k == 1) minSec(timerNow() + 999, t, sizeof(t));
      if (k == 2) minSec(watchNow(), t, sizeof(t));
      if (k == 3) { if (lightUser) snprintf(t, sizeof(t), "%d%%", lightUser * 100 / 255); else snprintf(t, sizeof(t), "%s", lang("Авто", "Auto")); }
      if (k == 4) snprintf(t, sizeof(t), "%s", cityTime);
      if (k == 5) snprintf(t, sizeof(t), "%s", WiFi.status() == WL_CONNECTED ? lang("Є зв'язок", "Online") : lang("Немає", "Offline"));
      label(t, x + 50, y + 87 + oy, rose);
    }
    strip.setFont(&ukFont);
    return;
  }

  const char* titles[] = {"", lang("Таймер", "Timer"), lang("Секундомір", "Stopwatch"), lang("Яскравість", "Brightness"), "Wi-Fi"};
  if (alertOn) label(lang("Час вийшов!", "Time's up!"), 160, 27 + oy, ink);
  else back(titles[setPage], 170);
  if (setPage != P_LIGHT) plate(6, 48, 308, 112, 15, oy);

  if (setPage == P_TIMER) {
    unsigned sec = (timerNow() + 999) / 1000;
    snprintf(t, sizeof(t), "%02u:%02u:%02u", sec / 3600, sec / 60 % 60, sec % 60);
    if (!alertOn) {
      strip.fillSmoothRoundRect(68 + timerUnit * 64, 62 + oy, 56, 86, 12, pink);     // the part that + and - change
      const char* units[] = {lang("год", "h"), lang("хв", "min"), lang("сек", "sec")};
      for (int k = 0; k < 3; k++) label(units[k], 96 + k * 64, 133 + oy, rose);
    }
    bigDigits(t, 160, 97 + oy, 26, 12);
    if (alertOn) button(lang("Добре", "OK"), 6, 168, 308, 62, true, oy);
    else {
      strip.fillSmoothRoundRect(14, 76 + oy, 42, 42, 13, fingerDown && inside(6, 48, 62, 112) ? blend(PINK, ROSE, 0.4f) : pink);
      strip.fillSmoothRoundRect(264, 76 + oy, 42, 42, 13, fingerDown && inside(252, 48, 62, 112) ? blend(PINK, ROSE, 0.4f) : pink);
      strip.drawWideLine(27, 97 + oy, 43, 97 + oy, 1.6f, rose);        // -
      strip.drawWideLine(277, 97 + oy, 293, 97 + oy, 1.6f, rose);      // +
      strip.drawWideLine(285, 89 + oy, 285, 105 + oy, 1.6f, rose);
      button(timerRun ? lang("Пауза", "Pause") : lang("Старт", "Start"), 6, 168, 151, 62, true, oy);
      button(lang("Скинути", "Reset"), 163, 168, 151, 62, false, oy);
    }
  }
  if (setPage == P_WATCH) {
    uint32_t ms = watchNow();
    snprintf(t, sizeof(t), "%02u:%02u:%02u.%u", (unsigned)(ms / 3600000), (unsigned)(ms / 60000 % 60),
             (unsigned)(ms / 1000 % 60), (unsigned)(ms / 100 % 10));
    bigDigits(t, 160, 104 + oy, 29, 13);
    button(watchRun ? lang("Стоп", "Stop") : lang("Старт", "Start"), 6, 168, 151, 62, true, oy);
    button(lang("Скинути", "Reset"), 163, 168, 151, 62, false, oy);
  }
  if (setPage == P_LIGHT) {
    int w = 60 + (dayLight - 20) * 228 / 235;
    plate(16, 64, 288, 62, 18, oy);
    strip.fillSmoothRoundRect(16, 64 + oy, w < 60 ? 60 : w, 62, 18, rose);
    icon(3, 44, 95 + oy, on_, rose);
    snprintf(t, sizeof(t), "%d%%", dayLight * 100 / 255);
    label(t, 160, 146 + oy, ink);
    button(lang("Авто: вночі темніше", "Auto: darker at night"), 6, 168, 308, 62, lightUser == 0, oy);
  }
  if (setPage == P_WIFI) {
    bool online = WiFi.status() == WL_CONNECTED;
    snprintf(t, sizeof(t), "%s", online ? WiFi.SSID().c_str() : lang("Немає зв'язку", "No connection"));
    label(t, 160, 76 + oy, ink);
    int power = WiFi.RSSI();
    label(!online ? lang("Пробую ще раз...", "Trying again...") : power > -60 ? lang("Сильний сигнал", "Strong signal") : power > -75 ? lang("Добрий сигнал", "Good signal") : lang("Слабкий сигнал", "Weak signal"), 160, 102 + oy, rose);
    label(wifiSure ? lang("Я перезапущусь, візьми телефон", "I'll restart, take your phone") : "", 160, 136 + oy, ink);
    button(wifiSure ? lang("Так, змінити", "Yes, change it") : lang("Змінити Wi-Fi", "Change Wi-Fi"), 6, 168, 308, 62, wifiSure, oy);
  }
}

bool meetToday = false;           // today is the day of the meeting
bool showMeet = false;            // the bottom line shows the countdown now, not the days together

void showNote(const char* text) {
  snprintf(noteStr, sizeof(noteStr), "%s", text);
  noteAt = millis();
}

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
    strip.drawString(noteAt ? noteStr : showMeet && meetStr[0] ? meetStr : daysStr, 160, 213 - top);
  }

  if (e < 0.2f && uiA >= 1)
    for (int m = 0; m < MINIS; m++)
      if (miniSeen(m) && miniY[m] + 24 >= top && miniY[m] - 14 < top + STRIP_H) drawMini(strip, m, miniX[m], miniY[m] - top);
  if (e < 0.2f && uiA >= 1) {
    strip.fillSmoothRoundRect(136, 3 - top, 48, 4, 2, blend(bgC, WHITE_C, 0.35f));   // pull down here: settings
    strip.fillSmoothRoundRect(136, 233 - top, 48, 4, 2, blend(bgC, WHITE_C, 0.35f)); // pull up here: quick answers
    if (timerRun || watchRun) {                       // the timer or the stopwatch is working: a small label
      char t[12];
      minSec(timerRun ? timerNow() + 999 : watchNow(), t, sizeof(t));
      strip.setFont(&ukFont);
      strip.setTextSize(1);
      int w = strip.textWidth(t) + 18;                // wider when there are hours
      strip.fillSmoothRoundRect(8, 14 - top, w, 28, 14, rgb(cardC));
      strip.setTextColor(rgb(WHITE_C));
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
      strip.drawString(lang("Від Ігоря", "From Ihor"), 26, 72 - top);
      for (int k = 0; k < pageLines; k++)
        strip.drawString(pageLine[k].c_str(), 26, 97 + (4 - pageLines) * 12 + k * 24 - top);
      strip.setTextDatum(middle_right);
      strip.drawString(countStr, 294, 72 - top);
      strip.setTextDatum(middle_center);
      if (pageNext < pageLen || pagePhoto >= 0 || hasNext) {      // one wide button
        strip.fillSmoothRoundRect(24, 186 - top, 272, 38, 16, blend(cardC, btnC, b));
        strip.setTextColor(blend(btnC, WHITE_C, b));
        strip.drawString(pageNext < pageLen ? lang("Далі", "Next") : pagePhoto >= 0 ? lang("Подивитись фото", "See the photo") : lang("Далі", "Next"), 160, 205 - top);
      } else {                                                    // the last page: Close and a heart for Ihor
        strip.fillSmoothRoundRect(24, 186 - top, 130, 38, 16, blend(cardC, btnC, b));
        strip.fillSmoothRoundRect(166, 186 - top, 130, 38, 16, blend(cardC, loveSent ? cardC : topC, b));
        uint16_t c = blend(btnC, WHITE_C, b);
        strip.setTextColor(c);
        strip.drawString(lang("Закрити", "Close"), 101, 205 - top);
        strip.drawWideLine(42, 200 - top, 52, 210 - top, 1, c);   // the x next to lang("Закрити", "Close")
        strip.drawWideLine(52, 200 - top, 42, 210 - top, 1, c);
        strip.setTextColor(blend(cardC, loveSent || LOOK == 1 ? WHITE_C : bgC, b));
        strip.drawString(loveSent ? lang("Надіслано ❤", "Sent ❤") : lang("Надіслати ❤", "Send ❤"), 231, 205 - top);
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
  if (setE > 0) drawSettings((int)((setPage >= P_SAY ? 1 - setE : setE - 1) * 240) - top);     // slides over everything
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
  if (english) return n == 1 ? one : many;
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
  if (months % 12 == 0) snprintf(out, size, lang("%d %s разом ❤", "%d %s together ❤"), months / 12, plural(months / 12, lang("рік", "year"), lang("роки", "years"), lang("років", "years")));
  else snprintf(out, size, lang("%d %s разом ❤", "%d %s together ❤"), months, plural(months, lang("місяць", "month"), lang("місяці", "months"), lang("місяців", "months")));
  return true;
}

void updateTexts(struct tm& now) {
  strftime(timeStr, sizeof(timeStr), "%H:%M", &now);
  static const char* const WEEK[] = {"Нд", "Пн", "Вт", "Ср", "Чт", "Пт", "Сб"};
  static const char* const WEEK_EN[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
  snprintf(dateStr, sizeof(dateStr), "%s, %02d.%02d.%d", english ? WEEK_EN[now.tm_wday] : WEEK[now.tm_wday], now.tm_mday, now.tm_mon + 1, now.tm_year + 1900);

  time_t nowSec = time(nullptr) + testShift;
  struct tm start = { };
  start.tm_year = 126;
  start.tm_mon = 7;
  start.tm_mday = 22;
  start.tm_isdst = -1;
  long ddate  = mktime(&start);
  long passedDays = (nowSec - ddate) / 3600 / 24;
  daysTogether = passedDays;
  snprintf(daysStr, sizeof(daysStr), lang("%ld %s разом", "%ld %s together"), passedDays, plural(passedDays, lang("день", "day"), lang("дні", "days"), lang("днів", "days")));
  specialToday = specialText(now, dateStr, sizeof(dateStr));     // on a special day it replaces the date

  meetStr[0] = 0;
  meetToday = false;
  int today = (now.tm_year + 1900) * 10000 + (now.tm_mon + 1) * 100 + now.tm_mday;        // 20261224
  if (meetDay && today <= meetYear * 10000 + meetMonth * 100 + meetDay) {                 // not over yet
    long n = daysUntil(meetDay, meetMonth);
    if (n == 0) { snprintf(meetStr, sizeof(meetStr), lang("Сьогодні зустріч ❤", "We meet today ❤")); specialToday = meetToday = true; }
    else if (n == 1) snprintf(meetStr, sizeof(meetStr), lang("Завтра зустріч ❤", "We meet tomorrow ❤"));
    else snprintf(meetStr, sizeof(meetStr), lang("%ld %s до зустрічі ❤", "%ld %s until we meet ❤"), n, plural(n, lang("день", "day"), lang("дні", "days"), lang("днів", "days")));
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
    snprintf(line1, sizeof(line1), "%s", lang(page.text, page.en));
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
  g.fillSmoothCircle(298, 22 - top, 15, rgb(LOOK == 1 ? botC : cardC));             // the x: back to the clock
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
    tft.drawString(lang("Це фото не відкривається", "This photo doesn't open"), 160, 120);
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
  label(lang("Маленьке нагадування", "A little reminder"), 150, 22 - top, blend(topC, WHITE_C, LOOK == 1 ? 0.7f : 0.3f));
  int step = reasonLines > 6 ? 21 : 26;
  for (int k = 0; k < reasonLines; k++)
    label(reasonLine[k].c_str(), 160, 135 + (2 * k - reasonLines + 1) * step / 2 - top, rgb(WHITE_C));
  strip.fillSmoothCircle(298, 22 - top, 15, rgb(btnC));          // the x
  strip.drawWideLine(292, 16 - top, 304, 28 - top, 1.3f, rgb(WHITE_C));
  strip.drawWideLine(304, 16 - top, 292, 28 - top, 1.3f, rgb(WHITE_C));

  if (!foilGone && top + STRIP_H > FY && top < FY + FH * 2) {
    // the foil is painted in the memory of the big heart, which is free now, then copied where it's not rubbed off
    uint16_t* paint = (uint16_t*)heart.getBuffer();
    uint16_t* out = (uint16_t*)strip.getBuffer();
    static uint16_t shade[136];                                  // the gradient, from the top left to the bottom right
    if (top < FY) for (int k = 0; k < 136; k++) {
      float t = k / 135.0f;
      shade[k] = __builtin_bswap16(t < 0.5f ? blend(topC, REAL_WHITE, 0.35f - 0.7f * t) : blend(topC, btnC, 2 * t - 1));
    }
    for (int y = 0; y < STRIP_H; y++)
      for (int x = FX; x < FX + FW * 2; x++) paint[y * 320 + x] = shade[(x + top + y) >> 2];
    LGFX_Sprite foil(&tft);
    foil.setBuffer(paint, 320, STRIP_H, 16);
    flatHeart(foil, 160, 100 - top, 20, blend(topC, REAL_WHITE, 0.75f));
    foil.setFont(&ukFont);
    foil.setTextDatum(middle_center);
    foil.setTextColor(rgb(LOOK == 1 ? WHITE_C : bgC));
    foil.drawString(lang("Зітри пальцем", "Scratch here"), 160, 176 - top);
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

// ---------- she draws for Ihor: swipe up ----------
// Every line is remembered as points. The picture in the memory (the "page") is made from these points whenever we need it:
// the whole sheet, a magnified part of it, or a piece of the big picture for Telegram.
const int SHEET_W = 320, SHEET_H = 192, SHEET_Y = 48;            // the sheet starts at this row, the buttons are above it:
                                                                 // our glass has a small crack near the top edge
uint8_t PEN[5][3] = {{14, 10, 16}, {255, 255, 255}, {255, 92, 122}, {255, 206, 84}, {96, 190, 255}};   // the sheet and 4 pens
const float PEN_R = 2.4f, ERASER_R = 10;                         // how thick they are (half of it, in pixels)
const float ZOOM = 2.5f;                                         // the magnifier
bool sketchOn = false;            // the page is open
bool sketchEmpty = true;
int sketchPen = 2, lastPen = 2;   // 1..4 = colour, 0 = eraser
uint16_t sketchLook[16];          // the colour of every value on the screen
int sendLook = 0;                 // the send button: 0 = plane, 1 = "wait", 2 = "it did not work"
bool zoomPick = false;            // the magnifier waits for a tap on the sheet

// ----- the page -----
// A point takes half a byte: 0 = empty, 1..12 = one of 4 colours and how strong it is (3 steps): the weak points at the edge
// make a line look smooth. The page lives in the memory of the heart and the strip, which are free while she draws.
int pageW = SHEET_W, pageH = SHEET_H;
float pageX = 0, pageY = 0, pageZoom = 1;                        // which part of the sheet it shows, and how big
int clipX0, clipY0, clipX1, clipY1;                              // draw only inside this part of the page
bool sketchQuiet = false;                                        // true = draw only in the memory, not on the screen

uint8_t* pageRow(int y) {
  int line = pageW / 2, first = 25600 / line;                    // so many rows fit into the memory of the heart
  return y < first ? (uint8_t*)heart.getBuffer() + y * line : (uint8_t*)strip.getBuffer() + (y - first) * line;
}
void clipAll() { clipX0 = clipY0 = 0; clipX1 = pageW - 1; clipY1 = pageH - 1; }
LGFX_Sprite& sketchCanvas(int h) {                               // a small picture in the free part of the strip's memory
  static LGFX_Sprite s(&tft);
  s.setBuffer((uint8_t*)strip.getBuffer() + 5120, 320, h, 16);
  return s;
}

#pragma GCC push_options
#pragma GCC optimize ("O2")
int lineTool = 2;                 // the pen of the line that is being drawn now...
float lineR = PEN_R;              // ...and how thick it is
// a piece of line with round ends, from one place of the sheet to another
void sketchLine(float x0, float y0, float x1, float y1) {
  float z = pageZoom, r = lineR * z;
  x0 = (x0 + 0.5f - pageX) * z - 0.5f; y0 = (y0 + 0.5f - pageY) * z - 0.5f;          // now in points of the page
  x1 = (x1 + 0.5f - pageX) * z - 0.5f; y1 = (y1 + 0.5f - pageY) * z - 0.5f;
  float left = x0 < x1 ? x0 : x1, right = x0 < x1 ? x1 : x0, top = y0 < y1 ? y0 : y1, bottom = y0 < y1 ? y1 : y0;
  if (right + r + 2 < clipX0 || left - r - 2 > clipX1 || bottom + r + 2 < clipY0 || top - r - 2 > clipY1) return;
  int xa = left - r - 1, xb = right + r + 2, ya = top - r - 1, yb = bottom + r + 2;
  if (xa < clipX0) xa = clipX0;
  if (xb > clipX1) xb = clipX1;
  if (ya < clipY0) ya = clipY0;
  if (yb > clipY1) yb = clipY1;
  if (xa > xb || ya > yb) return;
  float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy, part = len2 > 0 ? 1 / len2 : 0;
  float in2 = r > 0.5f ? (r - 0.5f) * (r - 0.5f) : 0, out2 = (r + 0.5f) * (r + 0.5f);
  uint16_t out[320];
  if (!sketchQuiet) { tft.startWrite(); tft.setAddrWindow(xa, ya + SHEET_Y, xb - xa + 1, yb - ya + 1); }
  for (int y = ya; y <= yb; y++) {
    uint8_t* row = pageRow(y);
    for (int x = xa; x <= xb; x++) {
      uint8_t* p = row + x / 2;
      int old = x & 1 ? *p & 15 : *p >> 4, now = old;
      float t = ((x - x0) * dx + (y - y0) * dy) * part;          // the nearest place on the line...
      t = t < 0 ? 0 : t > 1 ? 1 : t;
      float ex = x - x0 - t * dx, ey = y - y0 - t * dy, d2 = ex * ex + ey * ey;      // ...and how far it is
      if (d2 < out2) {
        int strong = d2 <= in2 ? 3 : (int)((r + 0.5f - sqrtf(d2)) * 3 + 0.5f);       // 0..3: how much of this point is covered
        if (!lineTool) { if (strong > 1) now = 0; }
        else if (old == 0 || (old - 1) / 3 == lineTool - 1) {                        // empty, or the same colour: the stronger one
          int before = old ? (old - 1) % 3 + 1 : 0;
          if (strong > before) now = (lineTool - 1) * 3 + strong;
        }
        else if (strong > 1) now = (lineTool - 1) * 3 + 3;                           // over another colour
        if (now != old) *p = x & 1 ? (*p & 0xF0) | now : (*p & 15) | now << 4;
      }
      if (!sketchQuiet) out[x - xa] = sketchLook[now];
    }
    if (!sketchQuiet) tft.writePixels((const lgfx::swap565_t*)out, xb - xa + 1);
  }
  if (!sketchQuiet) tft.endWrite();
}

// a smooth curve from a to c that bends towards b
void sketchCurve(float ax, float ay, float bx, float by, float cx, float cy) {
  int n = 1 + (fabsf(cx - ax) + fabsf(cy - ay)) * (pageZoom > 3 ? 0.4f : 0.22f);
  float x = ax, y = ay;
  for (int k = 1; k <= n; k++) {
    float t = (float)k / n, u = 1 - t;
    float x2 = u * u * ax + 2 * u * t * bx + t * t * cx, y2 = u * u * ay + 2 * u * t * by + t * t * cy;
    sketchLine(x, y, x2, y2);
    x = x2; y = y2;
  }
}

// a line = the pen goes down, moves from point to point, goes up. It runs through the middles between the points: so it is round
float penX, penY, midX, midY;
void penDown(int tool, bool fine, float x, float y) {
  lineTool = tool;
  lineR = (tool ? PEN_R : ERASER_R) / (fine ? ZOOM : 1);         // under the magnifier the lines are thinner
  penX = midX = x;
  penY = midY = y;
  sketchLine(x, y, x, y);
}
void penMove(float x, float y) {
  float nx = (penX + x) / 2, ny = (penY + y) / 2;
  sketchCurve(midX, midY, penX, penY, nx, ny);
  midX = nx; midY = ny;
  penX = x; penY = y;
}
void penUp() { sketchLine(midX, midY, penX, penY); }

// ----- the memory of all lines -----
// A point is one number: x (13 bits, 1/16 of a pixel) | y (12 bits) | kind (3 bits) | fine (1 bit: drawn under the magnifier)
// kind: 0 = the line goes on, 1..4 = a new line with this pen, 5 = a new line with the eraser, 6 = everything was cleared
uint32_t* dots = nullptr;
const int MAX_DOTS = 4000;
int dotCount = 0;
bool dotsFull = false;            // too many lines (she needs to draw for a long time to get here)

int dotKind(int k) { return dots[k] >> 25 & 7; }
bool dotFine(int k) { return dots[k] >> 28 & 1; }
float dotX(int k) { return (dots[k] & 0x1FFF) / 16.0f; }
float dotY(int k) { return (dots[k] >> 13 & 0xFFF) / 16.0f - 8; }
void remember(int kind, bool fine, float x, float y) {
  if (dotCount >= MAX_DOTS) { dotsFull = true; return; }
  uint32_t a = constrain(x, 0.0f, 319.0f) * 16, b = (constrain(y, -8.0f, 200.0f) + 8) * 16;
  dots[dotCount++] = a | b << 13 | (uint32_t)kind << 25 | (uint32_t)fine << 28;
}
bool canGoBack() { return dotCount > 0; }

// make the page again from the remembered points, but only inside the clip part. Nothing is shown yet
void drawDots() {
  for (int y = clipY0; y <= clipY1; y++) {
    uint8_t* row = pageRow(y);
    for (int x = clipX0; x <= clipX1; x++)
      if (!(x & 1) && x < clipX1) row[x++ / 2] = 0;              // two points at once
      else row[x / 2] &= x & 1 ? 0xF0 : 0x0F;
  }
  int from = 0;
  for (int k = 0; k < dotCount; k++) if (dotKind(k) == 6) from = k + 1;               // before that everything was cleared
  sketchEmpty = sketchQuiet = true;
  for (int k = from; k < dotCount; k++) {
    int kind = dotKind(k);
    if (kind) {
      if (k > from) penUp();
      penDown(kind % 5, dotFine(k), dotX(k), dotY(k));
      if (kind < 5) sketchEmpty = false;
    } else penMove(dotX(k), dotY(k));
  }
  if (dotCount > from) penUp();
  sketchQuiet = false;
}
void showPage() {                                                // the clip part of the page goes to the screen
  uint16_t out[320];
  tft.startWrite();
  tft.setAddrWindow(clipX0, clipY0 + SHEET_Y, clipX1 - clipX0 + 1, clipY1 - clipY0 + 1);
  for (int y = clipY0; y <= clipY1; y++) {
    const uint8_t* row = pageRow(y);
    for (int x = clipX0; x <= clipX1; x++) out[x - clipX0] = sketchLook[x & 1 ? row[x / 2] & 15 : row[x / 2] >> 4];
    tft.writePixels((const lgfx::swap565_t*)out, clipX1 - clipX0 + 1);
  }
  tft.endWrite();
}

// ----- when the finger goes up, the whole line gets nicer -----
// While she draws, the pen knows only the past. Now we know the whole line, so we can smooth it from both sides.
// An almost straight line becomes straight, an almost round circle becomes round. Everything else is only smoothed.
const bool SHAPE_HELP = true;     // false = only smooth
struct LineHelper {
  struct Pt { float x, y; };
  Pt *a = nullptr, *g = nullptr, *h = nullptr;                   // the points, and two places to work
  int m = 0;                                                     // how many points...
  float d = 1, len = 0;                                          // ...the distance between them, the length of the line
  const char* did = "nothing";

  static float dist(const Pt& p, const Pt& q) { return sqrtf((p.x - q.x) * (p.x - q.x) + (p.y - q.y) * (p.y - q.y)); }

  // The way from point k to the next one, in small steps. If the glass has lost the finger for a moment, there is a gap: then
  // we look where the line came from and where it went on, and close the gap with a curve
  static const int STEPS = 12;
  int way(int first, int k, float scale, Pt* out) {
    auto at = [&](int i) { return Pt{dotX(i) * scale, dotY(i) * scale}; };
    auto towards = [](Pt p, Pt q) { float s = dist(p, q); return s > 0 ? Pt{(q.x - p.x) / s, (q.y - p.y) / s} : Pt{0, 0}; };
    Pt p = at(k), q = at(k + 1);
    float s = dist(p, q);
    out[0] = p; out[1] = q;
    if (s < 9) return 1;
    int i = k, j = k + 1;
    while (i > first && dist(at(i), p) < 9) i--;
    while (j + 1 < dotCount && dist(at(j), q) < 9) j++;
    if (dist(at(i), p) < 4 || dist(at(j), q) < 4) return 1;      // too little is known about one side
    Pt u = towards(at(i), p), v = towards(q, at(j)), c = towards(p, q);
    if (u.x * c.x + u.y * c.y < 0.1f || v.x * c.x + v.y * c.y < 0.1f) return 1;      // a corner: stay straight
    float turn = fabsf(atan2f(u.x * v.y - u.y * v.x, u.x * v.x + u.y * v.y)), z = cosf(turn / 4), pull = s / (z * z);
    for (int n = 1; n <= STEPS; n++) {
      float t = (float)n / STEPS, t2 = t * t, t3 = t2 * t;
      float h0 = 2 * t3 - 3 * t2 + 1, h1 = (t3 - 2 * t2 + t) * pull, h2 = 3 * t2 - 2 * t3, h3 = (t3 - t2) * pull;
      out[n] = {h0 * p.x + h1 * u.x + h2 * q.x + h3 * v.x, h0 * p.y + h1 * u.y + h2 * q.y + h3 * v.y};
    }
    return STEPS;
  }

  bool load(int first, float scale) {                            // the remembered points -> points with equal distances
    int n = dotCount - first;
    Pt w[STEPS + 1];
    len = 0;
    for (int k = first; k + 1 < dotCount; k++) for (int c = way(first, k, scale, w), i = 0; i < c; i++) len += dist(w[i], w[i + 1]);
    if (n < 4 || len < 10) return false;
    m = min(300, max(8, (int)(len / 1.5f) + 1));
    d = len / (m - 1);
    a = (Pt*)malloc(m * sizeof(Pt) * 3);
    if (!a) return false;
    g = a + m; h = g + m;
    float gone = 0;
    int k = first, i = 0;
    while (i < m && k + 1 < dotCount) {
      int c = way(first, k, scale, w);
      for (int e = 0; e < c; e++) {
        Pt p = w[e], q = w[e + 1];
        float s = dist(p, q);
        while (i < m && i * d <= gone + s) { float t = s > 0 ? (i * d - gone) / s : 0; a[i++] = {p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t}; }
        gone += s;
      }
      k++;
    }
    while (i < m) a[i++] = {dotX(dotCount - 1) * scale, dotY(dotCount - 1) * scale};
    return true;
  }
  // every point becomes the average of its neighbours, the near ones count more. Behind the ends the line goes on like in a mirror
  void soften(const Pt* from, Pt* to, int n, float width) {
    float w[64], all = 0;
    int r = min(min((int)(3 * width + 1), n - 1), 63);
    for (int i = 0; i <= r; i++) { w[i] = expf(-0.5f * i * i / (width * width)); all += i ? 2 * w[i] : w[i]; }
    for (int i = 0; i < n; i++) {
      float x = from[i].x * w[0], y = from[i].y * w[0];
      for (int k = 1; k <= r; k++) {
        Pt p = i - k >= 0 ? from[i - k] : Pt{2 * from[0].x - from[k - i].x, 2 * from[0].y - from[k - i].y};
        Pt q = i + k < n ? from[i + k] : Pt{2 * from[n - 1].x - from[2 * n - 2 - i - k].x, 2 * from[n - 1].y - from[2 * n - 2 - i - k].y};
        x += (p.x + q.x) * w[k];
        y += (p.y + q.y) * w[k];
      }
      to[i] = {x / all, y / all};
    }
  }
  void smooth(int from, int n, float share, float most) {        // softened twice, so that round things do not shrink
    if (n < 6) return;
    float width = min(most, max(2.5f, (n - 1) * d / share)) / d;
    soften(a + from, g, n, width);
    soften(g, h, n, width);
    for (int i = 1; i < n - 1; i++) a[from + i] = {2 * g[i].x - h[i].x, 2 * g[i].y - h[i].y};
  }
  static float bend(const Pt* p, int i, int k) {                 // how much does the line turn here? In degrees
    float ux = p[i].x - p[i - k].x, uy = p[i].y - p[i - k].y, vx = p[i + k].x - p[i].x, vy = p[i + k].y - p[i].y;
    return atan2f(ux * vy - uy * vx, ux * vx + uy * vy) * 57.29578f;
  }

  // ----- almost straight? Then only two points stay -----
  bool isStraight() {
    int from = m * 0.12f, to = m * 0.88f;                        // the ends don't count: there are often small hooks
    float cx = 0, cy = 0, xx = 0, xy = 0, yy = 0;
    int n = to - from + 1;
    for (int i = from; i <= to; i++) { cx += a[i].x / n; cy += a[i].y / n; }
    for (int i = from; i <= to; i++) { float x = a[i].x - cx, y = a[i].y - cy; xx += x * x; xy += x * y; yy += y * y; }
    float angle = 0.5f * atan2f(2 * xy, xx - yy), ex = cosf(angle), ey = sinf(angle);
    float off = 0, lo = 1e9, hi = -1e9;
    for (int i = from; i <= to; i++) off = max(off, fabsf((a[i].y - cy) * ex - (a[i].x - cx) * ey));
    for (int i = 0; i < m; i++) { float s = (a[i].x - cx) * ex + (a[i].y - cy) * ey; lo = min(lo, s); hi = max(hi, s); }
    float l = hi - lo;
    if (l < 36 || len > l * 1.25f || off > 0.03f * l + 0.35f) return false;
    cx += ex * (lo + hi) / 2; cy += ey * (lo + hi) / 2;          // the middle
    float near = roundf(angle / (PI / 2)) * (PI / 2);
    if (fabsf(angle - near) < 0.13f) { ex = cosf(near); ey = sinf(near); }           // almost level or upright (7 degrees): make it exact
    if (ex * (a[m - 1].x - a[0].x) + ey * (a[m - 1].y - a[0].y) < 0) { ex = -ex; ey = -ey; }
    a[0] = {cx - ex * l / 2, cy - ey * l / 2};
    a[1] = {cx + ex * l / 2, cy + ey * l / 2};
    m = 2;
    did = "straight";
    return true;
  }

  // ----- almost a circle or an ellipse? -----
  bool isRound() {
    if (len < 36) return false;
    int bi = 0, bj = m - 1;
    float best = 1e9;
    for (int i = 0; i <= m * 0.18f; i += 2)                      // where does the line close? The rest are only loose ends
      for (int j = m * 0.6f; j < m; j += 2) {
        float c = dist(a[i], a[j]) + 0.12f * d * (i + m - 1 - j);
        if (c < best) { best = c; bi = i; bj = j; }
      }
    int n = bj - bi + 1;
    const Pt* q = a + bi;
    float p = (n - 1) * d, gap = dist(q[0], q[n - 1]);
    if (p < 34 || gap > 0.13f * p) return false;
    int k = max(1, (int)(5 / d));
    soften(q, g, n, min(5.0f, max(2.5f, p / 20)) / d);
    float turn = 0, corner = 0;
    for (int i = k; i < n - k; i++) { float t = bend(g, i, k); corner = max(corner, fabsf(t)); if (i % k == 0) turn += t; }
    turn = fabsf(turn);
    if (turn < 230 || turn > 470 || corner > 78) return false;   // it must go around once and have no corners
    // the best ellipse: x = x0 + a cos t + b sin t, y = y0 + c cos t + e sin t
    float S[3][3] = {}, R[3][2] = {};
    for (int i = 0; i < n; i++) {
      float t = i * d / (p + gap) * 2 * PI, B[3] = {1, cosf(t), sinf(t)};
      for (int u = 0; u < 3; u++) { for (int v = 0; v < 3; v++) S[u][v] += B[u] * B[v]; R[u][0] += B[u] * q[i].x; R[u][1] += B[u] * q[i].y; }
    }
    for (int u = 0; u < 3; u++)                                  // 3 equations, 3 unknowns, for x and for y
      for (int v = 0; v < 3; v++) if (v != u) {
        float f = S[v][u] / S[u][u];
        for (int w = 0; w < 3; w++) S[v][w] -= f * S[u][w];
        R[v][0] -= f * R[u][0]; R[v][1] -= f * R[u][1];
      }
    for (int u = 0; u < 3; u++) { R[u][0] /= S[u][u]; R[u][1] /= S[u][u]; }
    float E = (R[1][0] + R[2][1]) / 2, F = (R[1][0] - R[2][1]) / 2, G = (R[1][1] + R[2][0]) / 2, H = (R[1][1] - R[2][0]) / 2;
    float s1 = hypotf(E, H) + hypotf(F, G), s2 = fabsf(hypotf(E, H) - hypotf(F, G)), angle = (atan2f(H, E) + atan2f(G, F)) / 2;
    float size = sqrtf(s1 * s2), sum = 0, most = 0;
    if (s2 < 0.35f * s1) return false;
    for (int i = 0; i < n; i++) {
      float t = i * d / (p + gap) * 2 * PI;
      float e = hypotf(q[i].x - R[0][0] - R[1][0] * cosf(t) - R[2][0] * sinf(t), q[i].y - R[0][1] - R[1][1] * cosf(t) - R[2][1] * sinf(t));
      sum += e * e; most = max(most, e);
    }
    if (sqrtf(sum / n) > 0.115f * size || most > 0.27f * size) return false;
    if (s2 > 0.8f * s1) { s1 = s2 = size; angle = 0; }           // a circle
    float near = roundf(angle / (PI / 2)) * (PI / 2);
    if (fabsf(angle - near) < 0.24f) angle = near;               // lies or stands
    m = min(m, max(17, (int)(2 * PI * size / 4)));
    for (int i = 0; i < m; i++) {
      float t = i * 2 * PI / (m - 1), x = s1 * cosf(t), y = s2 * sinf(t);
      a[i] = {R[0][0] + x * cosf(angle) - y * sinf(angle), R[0][1] + x * sinf(angle) + y * cosf(angle)};
    }
    did = "round";
    return true;
  }

  void smoothParts() {                                           // corners stay corners: smooth only between them
    soften(a, h, m, 2.0f / d);
    int k = max(1, (int)(6 / d)), cuts[24], n = 0;
    cuts[n++] = 0;
    for (int i = k; i < m - k && n < 23; i++) {
      float t = fabsf(bend(h, i, k));
      if (t < 62 || i - cuts[n - 1] <= k) continue;
      bool top = true;
      for (int j = max(k, i - k); j <= min(m - k - 1, i + k); j++) if (fabsf(bend(h, j, k)) > t) top = false;
      if (top) cuts[n++] = i;
    }
    cuts[n++] = m - 1;
    for (int i = 0; i + 1 < n; i++) smooth(cuts[i], cuts[i + 1] - cuts[i] + 1, 16, 9);
    did = "smooth";
  }

  void help(int first) {                                         // first = where the last line starts
    int kind = dotKind(first);
    bool fine = dotFine(first);
    float scale = fine ? ZOOM : 1;                               // under the magnifier everything is bigger
    if (kind < 1 || kind > 4 || dotsFull || !load(first, scale)) return;
    bool shape = SHAPE_HELP && (isStraight() || isRound());
    if (!shape) smoothParts();
    int step = shape ? 1 : max(1, (int)(3 / d));                 // every 3 pixels is enough
    dotCount = first;
    for (int i = 0; i < m; i += step) remember(i ? 0 : kind, fine, a[i].x / scale, a[i].y / scale);
    if ((m - 1) % step) remember(0, fine, a[m - 1].x / scale, a[m - 1].y / scale);
    free(a);
    a = nullptr;
  }
};
#pragma GCC pop_options

// the part of the page where the line from dot "first" to the end lies
void clipLine(int first, float& x0, float& y0, float& x1, float& y1) {
  for (int k = first; k < dotCount; k++) {
    x0 = min(x0, dotX(k)); x1 = max(x1, dotX(k));
    y0 = min(y0, dotY(k)); y1 = max(y1, dotY(k));
  }
}

// the finger is up: make the last line nicer and draw this part of the page again
void finishLine() {
  int first = dotCount - 1;
  while (first > 0 && !dotKind(first)) first--;
  if (first < 0) return;
  float x0 = 999, y0 = 999, x1 = -999, y1 = -999, r = ERASER_R + 1;
  int before = dotCount - first;
  uint32_t t0 = millis();
  clipLine(first, x0, y0, x1, y1);
  LineHelper helper;
  helper.help(first);
  clipLine(first, x0, y0, x1, y1);
  clipX0 = max(0, (int)((x0 - r - pageX) * pageZoom)); clipX1 = min(pageW - 1, (int)((x1 + r - pageX) * pageZoom) + 1);
  clipY0 = max(0, (int)((y0 - r - pageY) * pageZoom)); clipY1 = min(pageH - 1, (int)((y1 + r - pageY) * pageZoom) + 1);
  if (clipX0 <= clipX1 && clipY0 <= clipY1) { drawDots(); showPage(); }
  clipAll();
  Serial.printf("line: %d points -> %d, %s, %u ms\n", before, dotCount - first, helper.did, (unsigned)(millis() - t0));
}

// ----- the buttons -----
bool undoLook = false;            // how the arrow looks now
void drawSketchTools() {
  undoLook = canGoBack();
  for (int part = 0; part < 2; part++) {
    LGFX_Sprite& s = sketchCanvas(24);
    int c = 24 - part * 24;                                      // the middle of the buttons
    uint16_t back = rgb(bgC), card = LOOK == 1 ? blend(bgC, botC, 0.13f) : rgb(cardC), white = rgb(WHITE_C), pale = blend(cardC, WHITE_C, 0.35f);
    auto box = [&](int x, bool on) {                             // a small button; on = with a white frame
      if (on) { s.fillSmoothRoundRect(x - 2, c - 18, 36, 36, 13, white); s.fillSmoothRoundRect(x, c - 16, 32, 32, 11, back); }
      else s.fillSmoothRoundRect(x, c - 16, 32, 32, 11, card);
    };
    s.fillSprite(back);
    s.fillSmoothCircle(20, c, 15, card);                         // the x
    s.drawWideLine(15, c - 5, 25, c + 5, 1.4f, white);
    s.drawWideLine(25, c - 5, 15, c + 5, 1.4f, white);
    for (int k = 1; k <= 4; k++) {                               // the pens; a ring around the chosen one
      int x = 26 + k * 26;
      if (k == sketchPen) { s.fillSmoothCircle(x, c, 12, white); s.fillSmoothCircle(x, c, 10, back); s.fillSmoothCircle(x, c, 8, rgb(PEN[k])); }
      else s.fillSmoothCircle(x, c, 9, rgb(PEN[k]));
    }
    box(148, !sketchPen);                                        // the eraser
    s.drawWideLine(157, c + 6, 171, c - 8, 3.2f, tft.color565(255, 170, 190));
    s.drawWideLine(157, c + 6, 161, c + 2, 3.6f, white);

    box(184, false);                                             // one step back: a bent arrow
    uint16_t arrow = undoLook ? white : pale;
    s.drawWideLine(191, c - 4, 201, c - 4, 1.3f, arrow);
    for (int k = 0; k < 6; k++) {
      float a = k * PI / 6, b = (k + 1) * PI / 6;
      s.drawWideLine(201 + 5.5f * sinf(a), c + 1.5f - 5.5f * cosf(a), 201 + 5.5f * sinf(b), c + 1.5f - 5.5f * cosf(b), 1.3f, arrow);
    }
    s.drawWideLine(201, c + 7, 194, c + 7, 1.3f, arrow);
    s.drawWideLine(191, c - 4, 195.5f, c - 8.5f, 1.3f, arrow);
    s.drawWideLine(191, c - 4, 195.5f, c + 0.5f, 1.3f, arrow);

    bool big = pageZoom > 1;                                     // the magnifier: + or, when it is on, -
    box(220, zoomPick || big);
    s.drawWideLine(238, c + 2, 244, c + 8, 1.6f, white);
    s.fillSmoothCircle(234, c - 2, 7, white);
    s.fillSmoothCircle(234, c - 2, 5, zoomPick || big ? back : card);
    s.drawWideLine(231.5f, c - 2, 236.5f, c - 2, 0.7f, white);
    if (!big) s.drawWideLine(234, c - 4.5f, 234, c + 0.5f, 0.7f, white);

    s.fillSmoothRoundRect(258, c - 17, 56, 34, 15, sketchEmpty ? card : rgb(topC));   // send: a paper plane
    uint16_t ink = sketchEmpty ? pale : LOOK == 1 ? white : back;
    if (sendLook == 1) for (int k = -1; k <= 1; k++) s.fillSmoothCircle(286 + k * 11, c, 3, ink);
    else if (sendLook == 2) { s.drawWideLine(286, c - 9, 286, c + 2, 1.8f, ink); s.fillSmoothCircle(286, c + 8, 2, ink); }
    else {
      s.fillTriangle(273, c, 299, c - 10, 282, c + 3, ink);
      s.fillTriangle(299, c - 10, 285, c + 5, 292, c + 10, ink);
      s.drawWideLine(273, c, 299, c - 10, 0.7f, ink);            // these lines make the edges smooth
      s.drawWideLine(273, c, 282, c + 3, 0.7f, ink);
      s.drawWideLine(299, c - 10, 292, c + 10, 0.7f, ink);
      s.drawWideLine(285, c + 5, 292, c + 10, 0.7f, ink);
      s.fillTriangle(282, c + 5, 282, c + 11, 287, c + 8, ink);
    }
    s.pushSprite(0, part * 24);
    tft.waitDMA();
  }
}

void sketchText(const char* text, int y) {                       // a pale text on the sheet. "" = only wipe this place
  LGFX_Sprite& s = sketchCanvas(30);
  s.fillSprite(rgb(PEN[0]));
  if (text[0]) {
    s.setFont(&ukFont);
    s.setTextSize(1);
    s.setTextDatum(middle_center);
    s.setTextColor(blend(PEN[0], WHITE_C, 0.5f));
    s.drawString(text, 160, 15);
  }
  s.pushSprite(0, SHEET_Y + y);
  tft.waitDMA();
}
void showSheet() {                                               // everything again
  clipAll();
  drawDots();
  showPage();
  if (sketchEmpty && pageZoom <= 1) sketchText(lang("Намалюй щось для Ігоря", "Draw something for Ihor"), 81);
}

void stepBack() {
  if (!canGoBack()) return;
  while (dotCount > 0 && !dotKind(--dotCount)) { }               // back to the start of the last line
  dotsFull = false;
  showSheet();
}

// what the page shows: the whole sheet, or a part around this place
void setZoom(float zoom, float x, float y) {
  pageZoom = zoom;
  pageX = constrain(x - SHEET_W / zoom / 2, 0.0f, SHEET_W - SHEET_W / zoom);
  pageY = constrain(y - SHEET_H / zoom / 2, 0.0f, SHEET_H - SHEET_H / zoom);
  zoomPick = false;
}

bool sketchLift;                  // the finger that opened the page is still on the glass
void openSketch() {
  dots = (uint32_t*)malloc(MAX_DOTS * 4);
  if (!dots) return;                                             // no memory now: next time
  const uint8_t LIGHT[3][3] = {{255, 251, 248}, {58, 34, 62}, {240, 160, 20}}, DARK[3][3] = {{14, 10, 16}, {255, 255, 255}, {255, 206, 84}};
  for (int c = 0; c < 3; c++) {                                  // light design: a white sheet, so a dark pen instead of the white one
    PEN[0][c] = (LOOK == 1 ? LIGHT : DARK)[0][c];
    PEN[1][c] = (LOOK == 1 ? LIGHT : DARK)[1][c];
    PEN[3][c] = (LOOK == 1 ? LIGHT : DARK)[2][c];
  }
  for (int v = 0; v < 16; v++) {
    int pen = v && v < 13 ? (v - 1) / 3 + 1 : 0;
    sketchLook[v] = __builtin_bswap16(blend(PEN[0], PEN[pen], pen ? ((v - 1) % 3 + 1) / 3.0f : 0));
  }
  dotCount = sendLook = 0;
  dotsFull = false;
  sketchPen = 2;
  pageW = SHEET_W; pageH = SHEET_H;
  setZoom(1, 0, 0);
  sketchOn = sketchLift = true;
  raining = false;
  fadeLight(dayLight, 0);
  showSheet();
  drawSketchTools();
  fadeLight(0, dayLight);
}

void closeSketch() {
  free(dots);
  dots = nullptr;
  dotCount = 0;
  sketchOn = false;
}

// ----- the drawing becomes a PNG file -----
// PNG = pieces with a name and a checksum. The picture itself is packed with "deflate". Its full version is long, but a
// drawing is mostly the same point again and again, so we need only one trick: "repeat the last byte n times".
struct PngWriter {
  File& f;
  uint8_t piece[600];
  int n = 4;                      // the first 4 bytes are the name of the piece
  bool ok = true;
  uint32_t bits = 0, sumA = 1, sumB = 0;
  int bitCount = 0, last = -1, run = 0;

  PngWriter(File& file) : f(file) { memcpy(piece, "IDAT", 4); }

  void write(const void* p, size_t len) { if (f.write((const uint8_t*)p, len) != len) ok = false; }
  void number(uint32_t v) { uint8_t b[4] = {(uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v}; write(b, 4); }
  void chunk(const uint8_t* p, int len) {                        // p = 4 letters of the name, then the data
    uint32_t crc = 0xFFFFFFFF;
    for (int i = 0; i < len; i++) {
      crc ^= p[i];
      for (int k = 0; k < 8; k++) crc = crc & 1 ? crc >> 1 ^ 0xEDB88320 : crc >> 1;
    }
    number(len - 4);
    write(p, len);
    number(~crc);
  }
  void out(uint8_t b) {
    piece[n++] = b;
    if (n == sizeof(piece)) { chunk(piece, n); n = 4; }
  }
  void put(uint32_t v, int count) {                              // a few bits
    bits |= v << bitCount;
    bitCount += count;
    while (bitCount >= 8) { out(bits); bits >>= 8; bitCount -= 8; }
  }
  void code(uint32_t v, int count) {                             // the same, but the other way round
    uint32_t r = 0;
    for (int k = 0; k < count; k++) r |= (v >> k & 1) << (count - 1 - k);
    put(r, count);
  }
  void symbol(int s) {                                           // the fixed code table of deflate
    if (s < 144) code(48 + s, 8);
    else if (s < 256) code(400 + s - 144, 9);
    else if (s < 280) code(s - 256, 7);
    else code(192 + s - 280, 8);
  }
  void repeat() {
    if (run < 3) { while (run > 0) { symbol(last); run--; } return; }
    int d = run - 3, extra = 0;
    if (run == 258) symbol(285);
    else {
      while (d >> extra >= 8) extra++;
      symbol(257 + extra * 4 + (d >> extra));
      put(d & ((1 << extra) - 1), extra);
    }
    code(0, 5);                                                  // "from 1 byte before"
    run = 0;
  }
  void add(uint8_t b) {                                          // one more byte of the picture
    sumA += b; if (sumA >= 65521) sumA -= 65521;
    sumB += sumA; if (sumB >= 65521) sumB -= 65521;
    if (b == last) { if (++run == 258) repeat(); return; }
    repeat();
    symbol(b);
    last = b;
  }
};

// The big picture for Telegram: 4 times bigger than the sheet, drawn again from the remembered points, so it is really sharp.
// It does not fit into the memory, so we make it in 16 pieces. The file also holds everything Telegram needs around the
// picture, so later it can be sent as it is.
bool saveSketch(const char* path) {
  const int BIG = 4, W = SHEET_W * BIG, H = SHEET_H * BIG, PIECE = 48;
  File f = LittleFS.open(path, "w");
  if (!f) return false;
  PngWriter* png = new PngWriter(f);
  if (!png) { f.close(); return false; }
  uint32_t t0 = millis();
  char head[640];
  int len = snprintf(head, sizeof(head),
    "--%s\r\nContent-Disposition: form-data; name=\"chat_id\"\r\n\r\n%s\r\n"
    "--%s\r\nContent-Disposition: form-data; name=\"caption\"\r\n\r\n🎨 Аліска намалювала це для тебе\r\n"
    "--%s\r\nContent-Disposition: form-data; name=\"photo\"; filename=\"drawing.png\"\r\nContent-Type: image/png\r\n\r\n",
    EDGE, MY_CHAT_ID, EDGE, EDGE);
  png->write(head, len);
  png->write("\x89PNG\r\n\x1a\n", 8);
  const uint8_t size[] = {'I','H','D','R', 0, 0, W >> 8, W & 255, 0, 0, H >> 8, H & 255, 4, 3, 0, 0, 0};    // half a byte per point, own colours
  png->chunk(size, sizeof(size));
  uint8_t table[4 + 16 * 3] = {'P','L','T','E'};                 // the same 16 values as on the page
  for (int v = 0; v < 16; v++) {
    int pen = v && v < 13 ? (v - 1) / 3 + 1 : 0, strong = pen ? (v - 1) % 3 + 1 : 0;
    for (int c = 0; c < 3; c++) table[4 + v * 3 + c] = PEN[0][c] + (PEN[pen][c] - PEN[0][c]) * strong / 3;
  }
  png->chunk(table, sizeof(table));
  png->out(0x78); png->out(1);                                   // "deflate" starts
  png->put(3, 3);
  pageW = W; pageH = PIECE; pageZoom = BIG; pageX = 0;
  for (int top = 0; top < H && png->ok; top += PIECE) {
    pageY = (float)top / BIG;
    clipAll();
    drawDots();
    for (int y = 0; y < PIECE; y++) {
      const uint8_t* row = pageRow(y);
      png->add(0);
      for (int k = 0; k < W / 2; k++) png->add(row[k]);
    }
  }
  pageW = SHEET_W; pageH = SHEET_H;
  setZoom(1, 0, 0);
  png->repeat();
  png->symbol(256);                                              // the end
  png->put(0, 7);
  uint32_t sum = png->sumB << 16 | png->sumA;
  for (int k = 24; k >= 0; k -= 8) png->out(sum >> k);
  if (png->n > 4) png->chunk(png->piece, png->n);
  png->chunk((const uint8_t*)"IEND", 4);
  len = snprintf(head, sizeof(head), "\r\n--%s--\r\n", EDGE);
  png->write(head, len);
  bool ok = png->ok;
  Serial.printf("drawing: %d points, %u bytes, %u ms, %s\n", dotCount, (unsigned)f.size(), (unsigned)(millis() - t0), ok ? "saved" : "NO SPACE");
  delete png;
  f.close();
  if (!ok) LittleFS.remove(path);
  return ok;
}

void sketchTap(int x) {                                          // the buttons above the sheet
  bool picking = zoomPick;
  zoomPick = false;
  if (x < 37) { closeSketch(); return; }                         // the x
  if (x < 144) sketchPen = constrain((x - 39) / 26 + 1, 1, 4);
  else if (x < 182) {                                            // the eraser. Again: everything
    if (sketchPen) { lastPen = sketchPen; sketchPen = 0; }
    else {
      sketchPen = lastPen;
      if (!sketchEmpty) { remember(6, false, 0, 0); showSheet(); }                   // the arrow can bring it back
    }
  }
  else if (x < 218) { stepBack(); picking = false; }
  else if (x < 255) {                                            // the magnifier
    if (pageZoom > 1) { setZoom(1, 0, 0); showSheet(); }
    else if (!picking) { zoomPick = true; sketchText(lang("Торкнись місця, яке збільшити", "Tap the place to zoom in"), 0); }
  }
  else if (!sketchEmpty) {                                       // send
    int k = 0;
    while (k < 3 && drawings & 1 << k) k++;                      // a free place for it
    sendLook = 1;
    drawSketchTools();
    char path[8];
    snprintf(path, sizeof(path), "/d%d", k);
    if (k < 3 && saveSketch(path)) {
      portENTER_CRITICAL(&photoLock);
      drawings = drawings | 1 << k;                              // the Telegram task sends it
      portEXIT_CRITICAL(&photoLock);
      showNote(WiFi.status() == WL_CONNECTED ? lang("Малюнок летить до Ігоря ❤", "Your drawing is flying to Ihor ❤") : lang("Надішлю, коли буде Wi-Fi ❤", "I'll send it when there is Wi-Fi ❤"));
      closeSketch();
      return;
    }
    sendLook = 2;
    showSheet();
  }
  if (picking && !zoomPick) showSheet();                         // the question at the top goes away
  drawSketchTools();
}

// how much does the line turn at its end? In radians for every pixel on the screen
float lineBend() {
  int n = dotCount - 1, i[3] = {n, n, n};
  for (int k = 1; k < 3; k++) {                                  // go back 12 pixels, and 12 pixels more
    while (i[k] > 0 && !dotKind(i[k]) && hypotf(dotX(i[k]) - dotX(i[k - 1]), dotY(i[k]) - dotY(i[k - 1])) * pageZoom < 12) i[k]--;
    if (k == 1) i[2] = i[1];
  }
  float ax = dotX(i[0]) - dotX(i[1]), ay = dotY(i[0]) - dotY(i[1]), bx = dotX(i[1]) - dotX(i[2]), by = dotY(i[1]) - dotY(i[2]);
  if (hypotf(ax, ay) * pageZoom < 8 || hypotf(bx, by) * pageZoom < 8) return 0;                              // the line is too short
  return atan2f(bx * ay - by * ax, bx * ax + by * ay) / 13;
}

// The pen hangs on a string behind the finger: it moves only when the string is tight. So small shaking does not reach it.
const float STRING = 4;                                          // pixels
void pullString(float& x, float& y, float toX, float toY) {
  float dx = toX - x, dy = toY - y, d = sqrtf(dx * dx + dy * dy);
  if (d <= STRING) return;
  x += dx * (d - STRING) / d;
  y += dy * (d - STRING) / d;
}

// for me: what does the glass say along a line? (only in the Serial Monitor)
struct Probe { float x, y, a, b, z1, z2; } probe[12];
int probes = 0;

// runs all the time while she draws
void sketchLoop() {
  static bool line = false, button = false, contact = false;     // she draws; she presses a button; the finger touches the glass
  static uint32_t contactAt = 0, lastAt = 0, usedAt = 0, stepAt = 0;
  static float waitX[14], waitY[14];                             // the last 14 readings wait here: when the finger goes up,
  static int waiting = 0;                                        // the very last ones are wrong, so they are never used
  static float fx, fy, vx, vy;                                   // the finger: place and speed
  static float ax, ay, bx, by, lastX, lastY;                     // a knot in the middle of the string, the pen, the last point
  static bool toolsOld = false;                                  // the buttons must be drawn again after this line
  static bool slid = false;                                      // the finger moved over the buttons: this is not a tap
  static float pressX, pressY;
  static int buttonX = 0, breaks = 0, longest = 0;
  static float softMin = 0, softMax = 0;
  const int WAIT = 14;
  float x, y;
  bool touch = readFinger(x, y);
  if (touch && probes < 12 && (!probes || fabsf(x - probe[probes - 1].x) + fabsf(y - probe[probes - 1].y) > 27)) {
    probe[probes++] = {x, y, rawA, rawB, rawZ1, rawZ2};
  }
  y -= SHEET_Y;                                                  // from here on: a place on the sheet. Above it are the buttons
  uint32_t ms = millis();
  if (sketchLift) {                                              // still the swipe that opened this page
    if (touch) lastAt = ms;
    line = button = contact = false;
    usedAt = ms;
    if (!touch && ms - lastAt > 60) { sketchLift = false; probes = 0; }
    delay(2);
    return;
  }

  // the middle one of 5 readings: a single crazy one disappears completely
  auto middle = [](const float* v) {
    float a[5];
    memcpy(a, v, sizeof(a));
    std::sort(a, a + 5);
    return a[2];
  };
  auto sheetX = [](float x) { return (x + 0.5f) / pageZoom + pageX - 0.5f; };         // from the screen to the sheet
  auto sheetY = [](float y) { return (y + 0.5f) / pageZoom + pageY - 0.5f; };
  auto startLine = [&](float x, float y) {
    if (y < 0) { button = true; slid = false; buttonX = pressX = x; pressY = y; return; }
    if (zoomPick) {                                              // the magnifier: this place
      setZoom(ZOOM, x, y);
      showSheet();
      drawSketchTools();
      sketchLift = true;                                         // wait until the finger goes up
      return;
    }
    line = true;
    fx = ax = bx = lastX = x;
    fy = ay = by = lastY = y;
    vx = vy = 0;
    breaks = longest = softMax = 0;
    softMin = 999;
    bool first = sketchEmpty && sketchPen;                       // the first line: the text goes away, the buttons light up
    if (first) { sketchEmpty = false; toolsOld = true; if (pageZoom <= 1) sketchText("", 81); }
    remember(sketchPen ? sketchPen : 5, pageZoom > 1, sheetX(x), sheetY(y));
    penDown(sketchPen, pageZoom > 1, sheetX(x), sheetY(y));
  };
  auto point = [&](float x, float y) {
    if (dotsFull) return;                                        // no place for more points
    remember(0, pageZoom > 1, sheetX(x), sheetY(y));
    penMove(sheetX(x), sheetY(y));
    lastX = x; lastY = y;
  };
  auto endLine = [&]() {                                         // the pen catches up with the finger
    if (fabsf(fx - lastX) + fabsf(fy - lastY) > 1.5f) point(fx, fy);
    penUp();
    line = false;
    for (int k = 0; k < probes; k++) Serial.printf("%s%.0f %.0f: %.0f %.0f %.0f %.0f", k % 6 ? " | " : k ? "\n" : "", probe[k].x, probe[k].y, probe[k].a, probe[k].b, probe[k].z1, probe[k].z2);
    Serial.println();
    probes = 0;
    Serial.printf("softness %.1f..%.1f, %d breaks, longest %d ms. ", softMin, softMax, breaks, longest);
    finishLine();
    if (toolsOld || sendLook || undoLook != canGoBack()) { toolsOld = false; sendLook = 0; drawSketchTools(); }
  };
  auto useFinger = [&](float x, float y) {
    uint32_t us = micros();
    float ms = (us - stepAt) / 1000.0f;                          // since the last time
    stepAt = us;
    if (button) {
      if (hypotf(x - pressX, y - pressY) > 16) slid = true;      // not a tap: she started to draw a bit too high
      if (slid && y >= 2) { button = false; startLine(x, y); }
      return;
    }
    if (!line) { startLine(x, y); return; }
    if (ms > 40) {                                               // the finger was away for a moment. Is it still the same line?
      breaks++;
      longest = max(longest, (int)ms);
      float dx = x - fx, dy = y - fy, way = sqrtf(vx * vx + vy * vy) * ms;          // it either waited where it was,
      float ex = dx - vx * ms, ey = dy - vy * ms;                                   // or it went straight on, as fast as before
      float dir = atan2f(vy, vx), half = constrain(lineBend() * way / 2, -1.6f, 1.6f);                       // or round the bend
      float c = fabsf(half) > 0.01f ? way * sinf(half) / half : way;
      float gx = dx - c * cosf(dir + half), gy = dy - c * sinf(dir + half);
      if (min(min(hypotf(dx, dy), hypotf(ex, ey)), hypotf(gx, gy)) > 14 + 0.3f * way) { endLine(); startLine(x, y); return; }
      fx = x; fy = y;
    } else {
      float k = 1 - expf(-ms / 14), oldX = fx, oldY = fy;        // a little smoothing in time
      fx += (x - fx) * k;
      fy += (y - fy) * k;
      if (ms > 0.3f) { float s = 1 - expf(-ms / 35); vx += ((fx - oldX) / ms - vx) * s; vy += ((fy - oldY) / ms - vy) * s; }
    }
    pullString(ax, ay, fx, fy);                                  // finger -> knot -> pen
    pullString(bx, by, ax, ay);
    if ((bx - lastX) * (bx - lastX) + (by - lastY) * (by - lastY) >= 4) point(bx, by);
    if (dotsFull) { endLine(); sketchLift = true; }              // no place left: never draw without an end
  };

  if (touch) {
    lastAt = usedAt = ms;
    if (!contact) { contact = true; contactAt = ms; waiting = 0; }
    if (line) { softMin = min(softMin, fingerSoft); softMax = max(softMax, fingerSoft); }
    if (ms - contactAt >= (line ? 6 : 14)) {                     // the very first readings are not exact: the finger is still landing
      waitX[waiting] = x; waitY[waiting++] = y;
      if (waiting == WAIT) {
        useFinger(middle(waitX), middle(waitY));
        for (int k = 1; k < WAIT; k++) { waitX[k - 1] = waitX[k]; waitY[k - 1] = waitY[k]; }
        waiting = WAIT - 1;
        if (sketchLift) waiting = 0;
      }
    }
  } else {
    if (contact && !line && !button && waiting) startLine(waitX[waiting / 2], waitY[waiting / 2]);     // a very short tap
    contact = false;
    if (button && ms - lastAt > 50) { button = false; if (!slid) sketchTap(buttonX); }
    else if (line && ms - lastAt > 220) endLine();               // really up, not just a moment of light touch
  }
  if (sketchOn && ms - usedAt > 600000) closeSketch();           // forgotten for 10 minutes
  delay(1);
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
    if (fingerY < 32) {
      if (fingerX > 250) showSettings(false);
      if (fingerX < 90) {                                        // the other language
        english = !english;
        prefs.putInt("lang", english);
        reasonVersion = reasonVersion + 1;                       // the small hearts make room for the longer text
        daysChanged = true;                                      // write the date and the days again
      }
      return false;
    }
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

// a tap on the pages that come from below. Returns true if she wants to draw
bool sayTap() {
  if (setPage == P_SAY) {
    if (fingerY < 34) { if (fingerX > 250) showSettings(false); }           // the x
    else if (fingerY >= 183) {
      if (!letterHas || fingerX < 160) return true;
      setPage = P_LETTERS;
    }
    else if (sayLit < 0) {
      sayLit = min(2, (int)(fingerY - 34) / 49) * 2 + (fingerX >= 151);
      sayAt = millis();
      sayAdd(sayLit);
    }
  } else if (setPage == P_LETTERS) {
    if (fingerY < 46) { if (fingerX < 130) setPage = P_SAY; return false; }  // Back
    int k = (fingerY >= 139) * 2 + (fingerX >= 160);
    if (!(letterHas >> k & 1)) return false;                                // not written yet
    letterText = readLetter(k);
    letterOpen = k;
    letterNext = 0;
    turnLetter();
    setPage = P_LETTER;
    setLetterBit(letterSeen, k, true);
    prefs.putInt("lseen", letterSeen);
    setLetterBit(letterTell, k, true);                                      // tell Ihor
  } else if (letterNext < (int)letterText.length()) turnLetter();            // a letter: the next page
  else if (fingerY >= 186) showSettings(false);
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
    showMsg(lang("Підключаюсь до Wi-Fi...", "Connecting to Wi-Fi..."), lang("Інша мережа? Тримай палець 2 с", "Other network? Hold for 2 s"));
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
  calmTouch();
  memcpy(touchMap, TOUCH_MAP, sizeof(touchMap));
  tft.setRotation(1);
  tft.setBrightness(200);
  tft.setTextColor(TFT_WHITE, TFT_BLACK);

  ukData.set(font_uk, sizeof(font_uk));
  ukFont.loadFont(&ukData);                    // our Ukrainian font
  smallData.set(font_small, sizeof(font_small));
  smallFont.loadFont(&smallData);

  prefs.begin("clock", false);                 // open storage "clock"
  tzChoice = prefs.getString("tzmode", "auto"); // default: find it by the internet address
  if (prefs.getBytesLength("touch") == sizeof(touchMap)) prefs.getBytes("touch", touchMap, sizeof(touchMap));       // found by /touch
  LOOK = prefs.getInt("look", 3);
  if (prefs.isKey("lang")) english = prefs.getInt("lang", 0) == 1;
  else askLanguage();

  wm.addParameter(english ? &tzParamEn : &tzParam);
  wm.setAPCallback(onPortalStart);
  wm.setSaveParamsCallback(onSaveParams);

  connectWifi();                               // Wi-Fi FIRST: it needs a lot of memory
  String tz = tzChoice == "warsaw" ? String(TZ_WARSAW) : tzChoice == "kyiv" ? String(TZ_KYIV)
            : prefs.getString("tzrule", TZ_KYIV);          // auto: start with the last one we found
  configTzTime(tz.c_str(), "pool.ntp.org", "time.google.com");

  storageOK = LittleFS.begin(true);            // photo storage (prepared by itself the first time)
  loadQueue();                                 // messages that were waiting before the power went out
  for (int k = 0; k < 3; k++) {                // drawings that were not sent yet
    char path[8];
    snprintf(path, sizeof(path), "/d%d", k);
    if (LittleFS.exists(path)) drawings = drawings | 1 << k;
  }
  loadPhotoList();
  loadDays();
  loadReasonList();
  loadLetters();
  meetYear = prefs.getInt("meety", 0);
  meetMonth = prefs.getInt("meetm", 0);
  meetDay = prefs.getInt("meetd", 0);
  lightUser = prefs.getInt("light", 0);
  sayNow = prefs.getInt("say", 0);             // quick answers that were not sent yet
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
  static uint32_t calmAt = 0;
  if (millis() - calmAt > 300 && lgfx::gpio_in(36)) { calmTouch(); calmAt = millis(); }      // nobody touches the glass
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
  if (introNow && !isOpen && viewId < 0 && !reasonOn && !sketchOn && !setOpen && setE <= 0) {
    playIntro(now);
    introNow = false;
    prefs.putBool("intro", false);          // only once
    lastMinute = -1;
    return;
  }

  // ----- /touch: the crosses -----
  if (touchAsk && !isOpen && viewId < 0 && !reasonOn && !sketchOn && !setOpen && setE <= 0) {
    calibrateTouch();
    touchAsk = false;
    tft.fillScreen(TFT_BLACK);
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
      storeMsg(last, old.substring(0, old.indexOf(',') + 1) + String(n) + String(PHOTO_END) + (english ? "I sent you " + String(n) + " photos ❤" : "Я надіслав тобі " + String(n) + " фото ❤"));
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
  if (timerRun && timerNow() == 0 && !sketchOn) {              // (while she draws it waits)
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
  if (sketchOn) {                                               // she is drawing
    sketchLoop();
    if (!sketchOn) {                                            // closed or sent: back to the clock
      updateMinis();
      if (noteAt) startRain(5);
      fadeLight(dayLight, 0);
      drawHeart(0, 1.0f);
      drawScreen();
      fadeLight(0, dayLight);
      redraw = true;
    }
    return;
  }
  if (updateMinis()) redraw = true;
  if (noteAt && millis() - noteAt > 8000) { noteAt = 0; redraw = true; }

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
  else if (pull == -1 && !settings && openE <= 0) {             // finger moved up: tell Ihor something
    showSettings(true);
    setPage = P_SAY;
    sayLit = -1;
    settings = true;
    pull = 0;
  }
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
    } else if (tap && setOpen && setE >= 1 && setPage >= P_SAY) {
      redraw = true;
      if (sayTap()) {                                           // she wants to draw
        setOpen = false;
        setE = 0;
        setPage = P_TILES;
        openSketch();
        return;
      }
    } else if (tap && setOpen && setE >= 1) {
      if (settingsTap(minuteOfDay)) {                           // the Photos tile
        openPhotos(photoIds[0]);
        photoAt = photoSince = millis();
        return;
      }
      redraw = true;
    } else if (pull == (setPage >= P_SAY ? 1 : -1) && setOpen) showSettings(false);
    if (setPage == P_SAY && setOpen && sayLit >= 0 && ms - sayAt > 600) showSettings(false);    // the button was lit long enough
    // holding + or - on the timer page: faster and faster
    if (down && !swiped && setPage == P_TIMER && setE >= 1 && !alertOn && fingerY > 60 && fingerY < 150 && (fingerX < 68 || fingerX > 252)
        && ms - downAt > 500 && ms - stepAt > 130) {
      stepAt = ms;
      held = true;                                              // so lifting the finger is not one more tap
      int step = ms - downAt > 2500 ? 5 : 1;
      changeTimer(fingerX < 68 ? -step : step);
      redraw = true;
    }
    if (setOpen && !alertOn && ms - usedAt > (setPage == P_LETTER ? 300000 : 120000) && setPage != P_WATCH && setPage != P_TIMER) showSettings(false);   // forgotten

    float target = setOpen ? 1 : 0;
    if (setE != target) {
      float t = clamp01((ms - setAt) / 380.0f);
      setE = t >= 1 ? target : lerpf(setFrom, target, 1 - (1 - t) * (1 - t) * (1 - t));
      redraw = true;
      if (setE <= 0 && !setOpen) {                              // closed
        if (setPage == P_LETTER) { startRain(8); letterText = String(); }        // she has read it: hearts
        if (sayLit >= 0) { startRain(5); showNote(WiFi.status() == WL_CONNECTED ? lang("Надіслано Ігорю ❤", "Sent to Ihor ❤") : lang("Надішлю, коли буде Wi-Fi ❤", "I'll send it when there is Wi-Fi ❤")); }
        sayLit = -1;
        setPage = P_TILES;
      }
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
