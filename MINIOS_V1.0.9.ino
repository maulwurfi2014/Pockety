#include <Arduino.h>
#include <SPI.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include <WiFiClientSecure.h>
#include <lwip/dns.h>
#include <lwip/ip_addr.h>
#include <WebServer.h>
#include <FS.h>
#include <LittleFS.h>
#include <Preferences.h>
#include <time.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>
#include <NimBLEDevice.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/semphr.h>
#include <stdlib.h>
#include <limits.h>
#include <ctype.h>

// ========================= PINS =========================
#define TFT_MOSI 18
#define TFT_SCLK 19
#define TFT_CS   21
#define TFT_DC   23
#define TFT_RST  22
#define TFT_BL   14
#define BTN_UP    7
#define BTN_LEFT  3
#define BTN_RIGHT 6
#define BTN_DOWN  0
#define BTN_OK    2
#define BTN_BT1   1

// Optional buzzer. -1 = no buzzer installed.
#define BUZZER_PIN -1

// ========================= COLORS =========================
#define C_BLACK    0x0000
#define C_WHITE    0xFFFF
#define C_BLUE     0x001F
#define C_GREEN    0x07E0
#define C_RED      0xF800
#define C_YELLOW   0xFFE0
#define C_GREY     0xC618
#define C_DARKGREY 0x7BEF
#define C_CYAN     0x07FF
#define C_WINBG    0xDEFB
#define C_WINTEXT  0x18E3
#define C_WINBLUE  0x1B5F
#define C_WINLIGHT 0xBDF7
#define C_FOLDER   0xFE80
// MiniOS 1.0.7 visual theme (RGB565).
#define C_NAVY     0x0841
#define C_PANEL    0x10A3
#define C_PANEL2   0x1905
#define C_ACCENT   0x05FF
#define C_MUTED    0x8C51
#define C_SUCCESS  0x05EF

// ========================= MINIOS VERSION =========================
#define MINIOS_VERSION "1.0.9"

// ========================= AI PROVIDERS =========================
// OpenAI Responses API. Embedded key (keep firmware private).
#define OPENAI_API_KEY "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"
#define OPENAI_API_HOST "api.openai.com"
#define OPENAI_API_PATH "/v1/responses"
#define OPENAI_MODEL "gpt-4.1-mini"
#define WEBSITE_AI_MAX_FILE_BYTES 12000
#define OPENAI_IDLE_TIMEOUT_MS 120000UL
#define OPENAI_MAX_RESPONSE_BYTES 32000


Adafruit_ST7789 tft(TFT_CS, TFT_DC, TFT_RST);

// Connectivity state used by the top-right status icons and popup.
bool bleKeyboardConnected = false;
bool lastShownWiFiConnected = false;
bool lastShownBLEConnected = false;
String connectionPopupText;
unsigned long connectionPopupUntil = 0;
bool popupVisible = false;
bool popupRendered = false;

// Shared globals required by WebDev handlers, which are defined early in the sketch.
const size_t EDITOR_MAX_BYTES = 8192;
int bleDeviceCount = 0;

void showConnectionPopup(const char *text) {
  connectionPopupText = text;
  connectionPopupUntil = millis() + 2500UL;
  popupVisible = true;
  popupRendered = false;
}

// Status icon forward declaration.
void drawStatusIcons();
void drawWiFiIcon(int x, int y, bool connected);
void drawBluetoothIcon(int x, int y, bool connected);
void drawMain();
void drawTerminal();
void drawGames();
void drawClassic();
void drawSettings();
void drawDisplay();
void drawWiFiList();
void drawWiFiPassword();
void drawWiFiStatus();
void drawBTMenu();
void drawAbout();
void drawExplorer();
void drawSnake();
void drawPong();
void drawClassicGame(const char *name);
void drawExplorer();
void drawEditor();
void drawEditorContentArea();
void openEditor(const String &path);
void handleEditor();
void redrawCurrentScreen();
void handleWebDevRoot();
void handleWebDevTerminal();
void handleWebDevTerminalClear();
void handleWebDevInfo();
void configureWebDevRoutes();
void drawLoadingSpinner(int cx, int cy, int frame);
void drawWebsiteAILoading();
void startWebsiteAITask();
void updateWebsiteAI();
void websiteAITask(void *parameter);

// ========================= BUTTONS =========================
bool lastUp = HIGH, lastDown = HIGH, lastLeft = HIGH;
bool lastRight = HIGH, lastOk = HIGH, lastBt1 = HIGH;
unsigned long lastButtonMs = 0;
const unsigned long DEBOUNCE_MS = 100;

bool readButton(uint8_t pin, bool &lastState) {
  bool s = digitalRead(pin);
  bool hit = false;
  if (s == LOW && lastState == HIGH && millis() - lastButtonMs > DEBOUNCE_MS) {
    hit = true;
    lastButtonMs = millis();
  }
  lastState = s;
  return hit;
}

bool btnUp()    { return readButton(BTN_UP, lastUp); }
bool btnDown()  { return readButton(BTN_DOWN, lastDown); }
bool btnLeft()  { return readButton(BTN_LEFT, lastLeft); }
bool btnRight() { return readButton(BTN_RIGHT, lastRight); }
bool btnOk()    { return readButton(BTN_OK, lastOk); }
bool btnBt1()   { return readButton(BTN_BT1, lastBt1); }

// ========================= DISPLAY =========================
int brightness = 100;
int userBrightness = 100;
int backlightPercent = 0;
bool displayReady = false;
unsigned long lastActivityMs = 0;
bool powerDimmed = false;
bool powerDisplayOff = false;
const unsigned long POWER_DIM_MS = 15000UL;
const unsigned long POWER_OFF_MS = 60000UL;
const int POWER_DIM_PERCENT = 3;

// Backlight driver: use a high PWM frequency so the LED backlight
// never produces visible low-frequency flicker during normal use or fades.
bool backlightPwmReady = false;
const uint32_t BACKLIGHT_PWM_FREQ = 20000; // 20 kHz
const uint8_t BACKLIGHT_PWM_BITS = 8;

void setupBacklightPwm() {
  pinMode(TFT_BL, OUTPUT);
  // Force the physical backlight OFF before configuring PWM.
  digitalWrite(TFT_BL, LOW);

  // ESP32 Arduino 3.x LEDC API.
  if (ledcAttach(TFT_BL, BACKLIGHT_PWM_FREQ, BACKLIGHT_PWM_BITS)) {
    backlightPwmReady = true;
    ledcWrite(TFT_BL, 0);
  } else {
    // Safe fallback for cores where LEDC attach fails.
    backlightPwmReady = false;
    digitalWrite(TFT_BL, LOW);
  }
}

void applyBacklight(int percent) {
  backlightPercent = constrain(percent, 0, 100);
  uint32_t duty = (uint32_t)((backlightPercent * 255L + 50L) / 100L);

  if (backlightPwmReady) {
    ledcWrite(TFT_BL, duty);
  } else {
    // Fallback only. LEDC should be used on the ESP32-C6.
    analogWrite(TFT_BL, (int)duty);
  }
}

void fadeBacklightTo(int targetPercent, uint16_t durationMs = 180) {
  targetPercent = constrain(targetPercent, 0, 100);

  int startPercent = backlightPercent;
  if (startPercent == targetPercent) {
    applyBacklight(targetPercent);
    return;
  }

  const int steps = 24;
  uint16_t stepDelay = durationMs / steps;
  if (stepDelay < 1) stepDelay = 1;

  for (int i = 1; i <= steps; ++i) {
    int value = startPercent +
                ((targetPercent - startPercent) * i) / steps;
    applyBacklight(value);
    delay(stepDelay);
  }

  applyBacklight(targetPercent);
}

void setBrightness(int v) {
  brightness = constrain(v, 0, 100);
  userBrightness = brightness;
  powerDimmed = false;
  powerDisplayOff = false;
  lastActivityMs = millis();

  // During the initial display setup keep the backlight OFF.
  // This prevents the ST7789 from visibly flashing while its
  // controller is reset and initialized.
  if (displayReady) {
    applyBacklight(brightness);
  }
}

void wakeDisplay() {
  lastActivityMs = millis();
  if (powerDimmed || powerDisplayOff) {
    powerDimmed = false;
    powerDisplayOff = false;
    brightness = userBrightness;

    // Smoothly restore the backlight instead of jumping from 0/3%
    // directly to the user's brightness.
    fadeBacklightTo(userBrightness, 180);
    redrawCurrentScreen();
  }
}

void updatePowerSaving() {
  unsigned long idle = millis() - lastActivityMs;
  if (!powerDisplayOff && idle >= POWER_OFF_MS) {
    powerDisplayOff = true;
    fadeBacklightTo(0, 160);
    return;
  }
  if (!powerDimmed && !powerDisplayOff && idle >= POWER_DIM_MS) {
    powerDimmed = true;
    int dimPercent = max(2, min(POWER_DIM_PERCENT, userBrightness));
    fadeBacklightTo(dimPercent, 180);
  }
}

// Initialize the ST7789 while the backlight is completely OFF.
// Then show the boot screen and fade the backlight in smoothly.
void initDisplaySmooth() {
  displayReady = false;

  // Keep the backlight electrically OFF before touching the controller.
  // This prevents the ST7789 reset/initialization sequence from becoming
  // visible through the panel.
  setupBacklightPwm();
  applyBacklight(0);

  // Hold the controller in reset while its power/backlight is dark.
  pinMode(TFT_RST, OUTPUT);
  digitalWrite(TFT_RST, LOW);
  delay(5);
  digitalWrite(TFT_RST, HIGH);
  delay(5);

  SPI.begin(TFT_SCLK, -1, TFT_MOSI, TFT_CS);

  // Adafruit_ST7789 performs the controller initialization here.
  // The backlight remains OFF for the entire operation.
  tft.init(240, 280);
  tft.setRotation(2);
  tft.setTextWrap(false);
  tft.fillScreen(C_BLACK);

  displayReady = true;
  applyBacklight(0);
}

void clearScreen() {
  tft.fillScreen(C_BLACK);
  tft.setTextWrap(false);
  tft.setTextColor(C_WHITE);
}

void drawWiFiIcon(int x, int y, bool connected) {
  uint16_t c = connected ? C_GREEN : C_GREY;
  // Small WiFi icon for the 240x280 portrait display.
  tft.drawLine(x - 7, y + 6, x, y, c);
  tft.drawLine(x + 7, y + 6, x, y, c);
  tft.drawLine(x - 5, y + 9, x, y + 5, c);
  tft.drawLine(x + 5, y + 9, x, y + 5, c);
  tft.fillCircle(x, y + 12, 1, c);
}

void drawBluetoothIcon(int x, int y, bool connected) {
  uint16_t c = connected ? C_GREEN : C_GREY;
  // Small Bluetooth symbol, kept safely inside the top-right area.
  tft.drawLine(x, y, x, y + 14, c);
  tft.drawLine(x, y, x + 6, y + 5, c);
  tft.drawLine(x + 6, y + 5, x, y + 9, c);
  tft.drawLine(x, y + 9, x + 6, y + 14, c);
  tft.drawLine(x + 6, y + 14, x, y + 14, c);
  tft.drawLine(x, y + 7, x - 5, y + 3, c);
  tft.drawLine(x - 5, y + 11, x, y + 7, c);
}

void drawStatusIcons() {
  const bool wifiConnected = WiFi.status() == WL_CONNECTED;
  // 240-pixel display: never draw beyond the right edge.
  tft.fillRect(192, 0, 48, 34, C_NAVY);
  drawWiFiIcon(204, 7, wifiConnected);
  drawBluetoothIcon(228, 7, bleKeyboardConnected);
}

void drawConnectionPopup() {
  if (!popupVisible) return;
  if ((int32_t)(millis() - connectionPopupUntil) >= 0) {
    popupVisible = false;
    popupRendered = false;
    redrawCurrentScreen();
    return;
  }
  if (popupRendered) return;
  const int x = 17, y = 38, w = 206, h = 30;
  tft.fillRoundRect(x, y, w, h, 6, C_PANEL);
  tft.drawRoundRect(x, y, w, h, 6, C_ACCENT);
  tft.setTextSize(1);
  tft.setTextColor(C_WHITE);
  tft.setCursor(x + 9, y + 11);
  String popupText = connectionPopupText;
  if (popupText.length() > 30) popupText = popupText.substring(0, 30);
  tft.print(popupText);
  popupRendered = true;
}


void title(const char *text) {
  tft.fillRect(0, 0, 240, 34, C_NAVY);
  tft.fillRect(0, 33, 240, 1, C_PANEL2);
  tft.fillRect(0, 0, 3, 34, C_ACCENT);
  tft.setTextColor(C_WHITE);
  tft.setTextSize(2);
  tft.setCursor(10, 9);
  String heading = text;
  if (heading.length() > 14) heading = heading.substring(0, 14);
  tft.print(heading);
  drawStatusIcons();
}

void item(int y, const char *text, bool selected) {
  const uint16_t bg = selected ? C_PANEL2 : C_PANEL;
  tft.fillRoundRect(8, y, 224, 35, 6, bg);
  if (selected) {
    tft.fillRoundRect(8, y + 3, 4, 29, 2, C_ACCENT);
    tft.drawRoundRect(8, y, 224, 35, 6, C_ACCENT);
  }
  tft.setTextSize(2);
  tft.setTextColor(selected ? C_WHITE : C_MUTED);
  tft.setCursor(19, y + 10);
  tft.print(text);
  if (selected) {
    tft.setTextSize(1);
    tft.setCursor(217, y + 13);
    tft.setTextColor(C_ACCENT);
    tft.print(">");
  }
}

void footer(const char *text) {
  tft.fillRect(0, 262, 240, 18, C_NAVY);
  tft.setTextSize(1);
  tft.setTextColor(C_MUTED);
  tft.setCursor(7, 267);
  tft.print(text);
}

// ========================= SCREENS =========================
enum Screen {
  MAIN_MENU,
  TERMINAL,
  EXPLORER_SCREEN,
  EDITOR_SCREEN,
  WEBSITE_AI_LOADING,
  GAMES_MENU,
  CLASSIC_MENU,
  SETTINGS_MENU,
  DISPLAY_MENU,
  WIFI_LIST,
  WIFI_PASSWORD,
  WIFI_STATUS,
  BT_MENU,
  ABOUT_SCREEN,
  SNAKE_GAME,
  PONG_GAME,
  TETRIS_GAME,
  BREAKOUT_GAME,
  INVADERS_GAME
};

Screen screen = MAIN_MENU;
int menuIndex = 0;

// Connectivity UI must be defined after Screen and screen are declared.
void updateConnectivityUI() {
  bool wifiNow = (WiFi.status() == WL_CONNECTED);
  bool bleNow = bleKeyboardConnected;

  if (wifiNow != lastShownWiFiConnected) {
    lastShownWiFiConnected = wifiNow;
    if (screen == MAIN_MENU) drawMain();
    else drawStatusIcons();
    if (wifiNow) showConnectionPopup("WiFi connected");
    else { connectionPopupUntil = 0; popupVisible = false; }
  }

  if (bleNow != lastShownBLEConnected) {
    lastShownBLEConnected = bleNow;
    drawStatusIcons();
    if (bleNow) showConnectionPopup("Bluetooth connected");
    else { connectionPopupUntil = 0; popupVisible = false; }
  }
}

// ========================= MAIN MENU =========================
const char *mainItems[] = {"Terminal", "Explorer", "Games", "Settings", "About"};

void drawMain() {
  tft.fillScreen(C_BLACK);
  title("MiniOS");
  // Compact live device information. No external APIs or sensors required.
  tft.fillRoundRect(8, 41, 224, 45, 7, C_PANEL);
  tft.setTextSize(1);
  tft.setTextColor(C_ACCENT);
  tft.setCursor(17, 49);
  tft.print("ESP32-C6  /  v"); tft.print(MINIOS_VERSION);
  tft.setTextColor(C_WHITE);
  tft.setCursor(17, 66);
  if (WiFi.status() == WL_CONNECTED) {
    String ssid = WiFi.SSID();
    if (ssid.length() > 15) ssid = ssid.substring(0, 15);
    tft.print("WiFi: "); tft.print(ssid);
  } else tft.print("WiFi: offline");
  tft.setCursor(174, 66);
  tft.print(ESP.getFreeHeap() / 1024); tft.print("KB");
  for (int i = 0; i < 5; ++i) item(91 + i * 34, mainItems[i], menuIndex == i);
  footer("UP/DOWN   OK=Open");
}

void redrawCurrentScreen() {
  switch (screen) {
    case MAIN_MENU: drawMain(); break;
    case TERMINAL: drawTerminal(); break;
    case EXPLORER_SCREEN: drawExplorer(); break;
    case EDITOR_SCREEN: drawEditor(); break;
    case WEBSITE_AI_LOADING: drawWebsiteAILoading(); break;
    case GAMES_MENU: drawGames(); break;
    case CLASSIC_MENU: drawClassic(); break;
    case SETTINGS_MENU: drawSettings(); break;
    case DISPLAY_MENU: drawDisplay(); break;
    case WIFI_LIST: drawWiFiList(); break;
    case WIFI_PASSWORD: drawWiFiPassword(); break;
    case WIFI_STATUS: drawWiFiStatus(); break;
    case BT_MENU: drawBTMenu(); break;
    case ABOUT_SCREEN: drawAbout(); break;
    case SNAKE_GAME: drawSnake(); break;
    case PONG_GAME: drawPong(); break;
    case TETRIS_GAME: drawClassicGame("Tetris"); break;
    case BREAKOUT_GAME: drawClassicGame("Breakout"); break;
    case INVADERS_GAME: drawClassicGame("Invaders"); break;
  }
}

// Forward declarations used by multiple sections.
void drawWiFiStatus();
void drawAbout();
void drawClassicGame(const char *name);
void drawExplorer();
void drawEditor();
void openEditor(const String &path);
void handleEditor();
void snakeStart();
void pongStart();
void snakeUpdate();
void pongUpdate();
void executeCommand(String command);
void cmdPing(String target);
void processBLEKeyboardInput();
void handleTerminal();

// BLE state is already declared near the display/status-icon code.
struct BLEKeyboardInfo;

// ========================= TERMINAL =========================
const char terminalKeyboard[] =
  "abcdefghijklmnopqrstuvwxyz"
  "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
  "0123456789"
  " !@#$%^&*()-_=+[]{}"
  ";:',.<>/?\\|`~";

int terminalCharIndex = 0;
bool terminalCharMode = false;
String terminalLine;

// Cached terminal text used for flicker-free incremental updates.
// Only the changed character region is redrawn; the whole input area is never cleared.
String terminalRenderedPrevLine;
String terminalRenderedCurrentLine;
bool terminalInputRenderValid = false;

// Terminal history / scrolling.
#define TERMINAL_HISTORY 200
#define TERMINAL_VISIBLE 5
String terminalOutput[TERMINAL_HISTORY];
int terminalOutputCount = 0;
int terminalScroll = 0; // 0 = newest output

void terminalClampScroll() {
  int maxScroll = terminalOutputCount - TERMINAL_VISIBLE;
  if (maxScroll < 0) maxScroll = 0;
  if (terminalScroll > maxScroll) terminalScroll = maxScroll;
  if (terminalScroll < 0) terminalScroll = 0;
}

void terminalPushLine(const String &line) {
  if (terminalOutputCount < TERMINAL_HISTORY) {
    terminalOutput[terminalOutputCount++] = line;
  } else {
    for (int i = 0; i < TERMINAL_HISTORY - 1; ++i)
      terminalOutput[i] = terminalOutput[i + 1];
    terminalOutput[TERMINAL_HISTORY - 1] = line;
  }
}

void terminalPrint(const String &s) {
  const int COLS = 39;
  if (s.length() == 0) { terminalPushLine(String()); terminalScroll = 0; return; }
  int start = 0;
  while (start < (int)s.length()) {
    int remaining = s.length() - start;
    int take = remaining > COLS ? COLS : remaining;
    if (remaining > COLS) {
      int split = -1;
      for (int j = take - 1; j > 0; --j) {
        if (s[start + j] == ' ') { split = j; break; }
      }
      if (split > 4) take = split;
    }
    String part = s.substring(start, start + take);
    part.trim();
    terminalPushLine(part);
    start += take;
    while (start < (int)s.length() && s[start] == ' ') ++start;
  }
  terminalScroll = 0;
}

void terminalPrint(const char *s) { terminalPrint(String(s)); }

void terminalPrintMultiline(const String &text) {
  int start = 0;
  while (start <= (int)text.length()) {
    int end = text.indexOf('\n', start);
    if (end < 0) end = text.length();
    String line = text.substring(start, end);
    line.replace("\r", "");
    terminalPrint(line);
    if (end == (int)text.length()) break;
    start = end + 1;
  }
}

void terminalClear() {
  terminalOutputCount = 0;
  terminalScroll = 0;
}

void terminalScrollUp() {
  int maxScroll = terminalOutputCount - TERMINAL_VISIBLE;
  if (maxScroll < 0) maxScroll = 0;
  if (terminalScroll < maxScroll) ++terminalScroll;
}

void terminalScrollDown() {
  if (terminalScroll > 0) --terminalScroll;
}

// Update only the terminal prompt/input line(s).
// This is deliberately a small SPI update so typing does not flash the
// rest of the display.
void drawTerminalInputLine() {
  // Flicker-free incremental rendering:
  // 1) never call fillScreen()/large fillRect() while typing;
  // 2) render text with a background color so old glyphs are overwritten;
  // 3) update only the characters from the first changed position onward.
  tft.setTextWrap(false);
  tft.setTextSize(1);
  tft.setTextColor(C_GREEN, C_BLACK);

  String line = terminalLine;
  String lowered = line;
  lowered.toLowerCase();
  if (lowered.startsWith("wifi connect ")) {
    // WiFi passwords may contain spaces. Never render any credential text.
    line = "wifi connect ********";
  } else if (lowered.startsWith("minios openai key ") ||
             lowered.startsWith("minios groq key ") ||
             lowered.startsWith("minios gemini key ")) {
    int separator = line.lastIndexOf(' ');
    if (separator >= 0 && separator + 1 < (int)line.length()) {
      line = line.substring(0, separator + 1) + "********";
    }
  }
  int lastNL = line.lastIndexOf('\n');
  String prev = (lastNL >= 0) ? line.substring(0, lastNL) : String();
  String currentLine = (lastNL >= 0) ? line.substring(lastNL + 1) : line;

  if (currentLine.length() > 36)
    currentLine = currentLine.substring(currentLine.length() - 36);
  if (prev.length() > 37) {
    int nl = prev.lastIndexOf('\n');
    if (nl >= 0) prev = prev.substring(nl + 1);
    else prev = prev.substring(prev.length() - 37);
  }

  // Build fixed-width strings. Spaces use C_BLACK as the text background,
  // therefore shrinking a line/backspacing also removes the old glyph.
  String prevRender = prev;
  while (prevRender.length() < 37) prevRender += ' ';

  String curRender = currentLine;
  if (curRender.length() < 36)
    curRender += '_';
  else
    curRender = curRender.substring(0, 36);
  while (curRender.length() < 37) curRender += ' ';

  // The '#' prompt is static and never needs to be cleared.
  tft.setCursor(4, 185);
  tft.setTextColor(C_GREEN, C_BLACK);
  tft.print('#');

  auto firstDifference = [](const String &a, const String &b) -> int {
    int n = a.length();
    if (b.length() < n) n = b.length();
    for (int i = 0; i < n; ++i) {
      if (a[i] != b[i]) return i;
    }
    return (a.length() == b.length()) ? -1 : n;
  };

  int prevDiff = terminalInputRenderValid
                   ? firstDifference(terminalRenderedPrevLine, prevRender)
                   : 0;
  if (prevDiff >= 0 && prevDiff < 37) {
    tft.setCursor(13 + prevDiff * 6, 149);
    tft.print(prevRender.substring(prevDiff));
  }

  int curDiff = terminalInputRenderValid
                  ? firstDifference(terminalRenderedCurrentLine, curRender)
                  : 0;
  if (curDiff >= 0 && curDiff < 37) {
    tft.setCursor(13 + curDiff * 6, 185);
    tft.print(curRender.substring(curDiff));
  }

  terminalRenderedPrevLine = prevRender;
  terminalRenderedCurrentLine = curRender;
  terminalInputRenderValid = true;
}

// Draw the lower terminal controls. This is used when entering/leaving
// keyboard mode or after scrolling, not on every ordinary keypress.
void drawTerminalInputArea() {
  drawTerminalInputLine();

  // Controls below the prompt are separate from the typing area.
  tft.fillRect(0, 202, 240, 78, C_BLACK);
  tft.setTextWrap(false);

  if (terminalCharMode) {
    tft.fillRoundRect(9, 208, 222, 40, 6, C_PANEL);
    tft.setTextColor(C_YELLOW);
    tft.setTextSize(2);
    tft.setCursor(132, 215);
    tft.print(terminalKeyboard[terminalCharIndex]);

    tft.setTextSize(1);
    tft.setTextColor(C_WHITE);
    tft.setCursor(5, 250);
    tft.print("UP/DOWN=Char  RIGHT/OK=Add");
  } else {
    tft.setTextColor(C_GREEN);
    tft.setTextSize(1);

    tft.setCursor(5, 203);
    if (terminalScroll > 0) {
      tft.print("SCROLL UP ");
      tft.print(terminalScroll);
      tft.print("  DOWN=newer");
    } else {
      tft.print("latest");
    }

    tft.setCursor(5, 220);
    tft.print("LEFT=Keyboard  BT1=Backspace");
    tft.setCursor(5, 238);
    tft.print("UP/DOWN=Scroll  OK=Execute");

    if (bleKeyboardConnected) {
      tft.setCursor(205, 250);
      tft.print("BLE-KB");
    }
  }
}

void drawTerminal() {
  // Full render is used only when entering the terminal, scrolling,
  // executing a command, or changing terminal mode. It is NOT used
  // for every typed character.
  terminalInputRenderValid = false;
  clearScreen();
  title("Terminal");
  // Output and prompt are framed, but typing still updates only changed glyphs.
  tft.drawRoundRect(2, 38, 236, 104, 5, C_PANEL2);
  tft.drawFastHLine(9, 141, 221, C_ACCENT);
  tft.drawRoundRect(2, 146, 236, 54, 5, C_PANEL2);

  // Green Linux-terminal style text.
  tft.setTextSize(1);
  tft.setTextColor(C_GREEN);

  int first = terminalOutputCount - TERMINAL_VISIBLE - terminalScroll;
  if (first < 0) first = 0;
  int last = first + TERMINAL_VISIBLE;
  if (last > terminalOutputCount) last = terminalOutputCount;

  int y = 45;
  for (int i = first; i < last; ++i) {
    String line = terminalOutput[i];
    if (line.length() > 43) line = line.substring(0, 43);
    tft.setCursor(4, y);
    tft.print(line);
    y += 18;
  }

  drawTerminalInputArea();
}

// ========================= WIFI =========================
int wifiCount = 0, wifiIndex = 0;
#define WIFI_MAX 12
String wifiNames[WIFI_MAX];
int wifiRSSI[WIFI_MAX];
String wifiPassword;
unsigned long lastAutoWiFiScan = 0;
unsigned long lastWiFiReconnect = 0;
unsigned long lastStatusIconDraw = 0;
bool wifiScanPending = false;
const unsigned long AUTO_SCAN_INTERVAL_MS = 90000UL;
Preferences wifiPrefs;
bool wifiPrefsReady = false;
Preferences groqPrefs;
bool groqPrefsReady = false;
Preferences openaiPrefs;
bool openaiPrefsReady = false;
SemaphoreHandle_t websiteAIDataMutex = nullptr;

// ========================= MINI WEB HOST =========================
WebServer websiteServer(80);
bool websiteServerRunning = false;
bool webDevEnabled = false;
unsigned long websiteContentVersion = 1;
String websiteTitle = "MiniOS Website";
String websiteBody = "Hello from MiniOS!";

bool websiteLoad() {
  if (!LittleFS.exists("/website/index.html")) return false;
  File f = LittleFS.open("/website/index.html", "r");
  if (!f) return false;
  String html = f.readString();
  f.close();
  int titleStart = html.indexOf("<title>");
  int titleEnd = html.indexOf("</title>");
  if (titleStart >= 0 && titleEnd > titleStart) websiteTitle = html.substring(titleStart + 7, titleEnd);
  int pStart = html.indexOf("<p>");
  int pEnd = html.indexOf("</p>");
  if (pStart >= 0 && pEnd > pStart) websiteBody = html.substring(pStart + 3, pEnd);
  return true;
}

void websiteNoCache();
String savedOpenAIApiKey();

void websiteNoCache() {
  websiteServer.sendHeader("Cache-Control", "no-store, no-cache, must-revalidate, max-age=0");
  websiteServer.sendHeader("Pragma", "no-cache");
  websiteServer.sendHeader("Expires", "0");
}

String websiteHtml() {
  if (!LittleFS.exists("/website/index.html")) return "<html><body><h1>MiniOS</h1><p>No website created.</p></body></html>";
  File f = LittleFS.open("/website/index.html", "r");
  if (!f) return "<html><body><h1>MiniOS</h1><p>Website file error.</p></body></html>";
  String html = f.readString();
  f.close();
  return html;
}

void handleWebsiteRoot() {
  if (webDevEnabled) { handleWebDevRoot(); return; }
  websiteNoCache();
  websiteServer.send(200, "text/html; charset=utf-8", websiteHtml());
}

String websiteMimeType(const String &path) {
  String p = path;
  p.toLowerCase();
  if (p.endsWith(".html") || p.endsWith(".htm")) return "text/html; charset=utf-8";
  if (p.endsWith(".css")) return "text/css; charset=utf-8";
  if (p.endsWith(".js")) return "application/javascript; charset=utf-8";
  if (p.endsWith(".json")) return "application/json; charset=utf-8";
  if (p.endsWith(".txt")) return "text/plain; charset=utf-8";
  if (p.endsWith(".png")) return "image/png";
  if (p.endsWith(".jpg") || p.endsWith(".jpeg")) return "image/jpeg";
  if (p.endsWith(".gif")) return "image/gif";
  if (p.endsWith(".svg")) return "image/svg+xml";
  if (p.endsWith(".ico")) return "image/x-icon";
  return "application/octet-stream";
}

void handleWebsiteNotFound() {
  String uri = websiteServer.uri();
  if (!uri.startsWith("/")) uri = "/" + uri;
  if (uri.indexOf("..") >= 0 || uri.indexOf('\\') >= 0) {
    websiteServer.send(400, "text/plain; charset=utf-8", "Bad path");
    return;
  }
  String path = "/website" + uri;
  if (path.endsWith("/")) path += "index.html";
  if (!LittleFS.exists(path)) {
    websiteServer.send(404, "text/plain; charset=utf-8", "MiniOS web server: 404 Not Found");
    return;
  }
  File f = LittleFS.open(path, "r");
  if (!f || f.isDirectory()) {
    if (f) f.close();
    websiteServer.send(404, "text/plain; charset=utf-8", "File not found");
    return;
  }
  websiteNoCache();
  websiteServer.streamFile(f, websiteMimeType(path));
  f.close();
}



String jsonEscape(const String &input) {
  String out;
  out.reserve(input.length() + 32);
  for (size_t i = 0; i < input.length(); ++i) {
    unsigned char c = (unsigned char)input[i];
    if (c == '\\') out += "\\\\";
    else if (c == '"') out += "\\\"";
    else if (c == '\b') out += "\\b";
    else if (c == '\f') out += "\\f";
    else if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (c == '\t') out += "\\t";
    else if (c < 0x20) {
      static const char hex[] = "0123456789abcdef";
      out += "\\u00";
      out += hex[(c >> 4) & 0x0F];
      out += hex[c & 0x0F];
    } else {
      out += (char)c;
    }
  }
  return out;
}

String webDevSystemInfo() {
  String out;
  out += "MiniOS " + String(MINIOS_VERSION) + "\n";
  out += "Chip: ESP32-C6\n";
  out += "CPU: " + String((unsigned long)ESP.getCpuFreqMHz()) + " MHz\n";
  out += "Cores: " + String((int)ESP.getChipCores()) + "\n";
  out += "Heap free: " + String((unsigned long)ESP.getFreeHeap()) + " B\n";
  out += "Heap min: " + String((unsigned long)ESP.getMinFreeHeap()) + " B\n";
  out += "Flash: " + String((unsigned long)ESP.getFlashChipSize()) + " B\n";
  out += "LittleFS total: " + String((unsigned long)LittleFS.totalBytes()) + " B\n";
  out += "LittleFS used: " + String((unsigned long)LittleFS.usedBytes()) + " B\n";
  out += "Uptime: " + String(millis() / 1000UL) + " s\n";
  return out;
}

String webDevWifiInfo() {
  if (WiFi.status() != WL_CONNECTED) return "Disconnected";
  String out;
  out += "SSID: " + WiFi.SSID() + "\n";
  out += "IP: " + WiFi.localIP().toString() + "\n";
  out += "Gateway: " + WiFi.gatewayIP().toString() + "\n";
  out += "Subnet: " + WiFi.subnetMask().toString() + "\n";
  out += "DNS: " + WiFi.dnsIP().toString() + "\n";
  out += "RSSI: " + String(WiFi.RSSI()) + " dBm\n";
  return out;
}

void handleWebDevRoot() {
  String html = R"HTML(<!doctype html><html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>MiniOS DevTools</title><style>
body{margin:0;background:#0b0f14;color:#d7e2ea;font-family:Arial,sans-serif}.top{padding:16px;background:#111923;border-bottom:1px solid #263442}.top h1{margin:0;color:#65e6a5}.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(250px,1fr));gap:12px;padding:14px}.card{background:#121a23;border:1px solid #293746;border-radius:10px;padding:14px}.card h2{font-size:16px;margin:0 0 10px;color:#72b7ff}.info{white-space:pre-wrap;font-family:monospace;font-size:13px;line-height:1.5}.term{margin:14px}.terminal{background:#050805;border:1px solid #29402d;border-radius:10px;padding:12px}.out{height:330px;overflow:auto;white-space:pre-wrap;font-family:monospace;color:#65e6a5;background:#020402;padding:10px}.row{display:flex;gap:8px;margin-top:8px}.row input,.row textarea{flex:1;background:#0c120d;color:#65e6a5;border:1px solid #36563d;padding:10px;font-family:monospace;box-sizing:border-box}.row button,.toolbtn{background:#1e6f4b;color:white;border:0;border-radius:6px;padding:10px 14px;cursor:pointer}.muted{color:#91a0ad;font-size:12px}.explorer{margin:14px}.pathbar{display:flex;gap:8px;margin-bottom:10px}.pathbar input{flex:1;background:#0c1117;color:#d7e2ea;border:1px solid #344555;padding:9px;font-family:monospace}.files{border:1px solid #293746;border-radius:8px;overflow:hidden}.file{display:flex;align-items:center;gap:10px;padding:9px 11px;border-bottom:1px solid #202b36;cursor:pointer}.file:last-child{border-bottom:0}.file:hover{background:#17212b}.fname{flex:1;font-family:monospace}.fsize{color:#91a0ad;font-size:12px}.editor{margin-top:10px}.editor textarea{width:100%;min-height:280px;background:#050805;color:#65e6a5;border:1px solid #36563d;padding:10px;font-family:monospace;box-sizing:border-box}.badge{display:inline-block;padding:3px 7px;border-radius:5px;background:#263746;font-size:11px}</style></head><body><div class="top"><h1>MiniOS DevTools</h1><div class="muted">ESP32-C6 local development console</div></div><div class="grid"><div class="card"><h2>System</h2><div id="sys" class="info">Loading...</div></div><div class="card"><h2>WiFi</h2><div id="wifi" class="info">Loading...</div></div><div class="card"><h2>Bluetooth</h2><div id="bt" class="info">Loading...</div></div><div class="card"><h2>Storage</h2><div id="fs" class="info">Loading...</div></div><div class="card"><h2>Services</h2><div id="svc" class="info">Loading...</div></div></div><div class="explorer"><div class="card"><h2>File Explorer <span class="badge">LittleFS</span></h2><div class="pathbar"><input id="path" value="/"><button class="toolbtn" onclick="loadDir($('path').value)">Open</button><button class="toolbtn" onclick="goUp()">Up</button></div><div id="files" class="files">Loading...</div><div class="editor"><div class="muted" id="editname">No file selected</div><textarea id="editor" spellcheck="false" placeholder="Select a text file..."></textarea><div class="row"><button class="toolbtn" onclick="saveFile()">Save</button><button class="toolbtn" onclick="closeEditor()">Close</button></div></div></div></div><div class="term"><div class="terminal"><h2>MiniOS Terminal</h2><div id="out" class="out"></div><div class="row"><input id="cmd" autocomplete="off" placeholder="# command"><button onclick="runCmd()">Run</button><button onclick="clearTerm()">Clear</button></div></div></div><script>
const $=id=>document.getElementById(id);function esc(s){return String(s).replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('>','&gt;').replaceAll('"','&quot;')}
async function info(){let r=await fetch('/dev/info');if(!r.ok)return;let j=await r.json();$('sys').textContent=j.system;$('wifi').textContent=j.wifi;$('bt').textContent=j.bluetooth;$('fs').textContent=j.filesystem;$('svc').textContent=j.services}
async function runCmd(){let i=$('cmd'),c=i.value;if(!c)return;let r=await fetch('/dev/terminal',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:'cmd='+encodeURIComponent(c)});let j=await r.json();$('out').textContent+=j.output+'\n';$('out').scrollTop=$('out').scrollHeight;i.value='';i.focus();info()}
async function clearTerm(){await fetch('/dev/terminal/clear',{method:'POST'});$('out').textContent=''}
function join(a,b){if(a=='/')return '/'+b;return a.replace(/\/$/,'')+'/'+b}
async function loadDir(path){if(!path)path='/';let r=await fetch('/dev/explorer?path='+encodeURIComponent(path));let j=await r.json();if(j.error){$('files').textContent=j.error;return} $('path').value=j.path;let h='';if(j.path!='/')h+='<div class="file" onclick="goUp()"><span>📁</span><span class="fname">..</span></div>';for(const f of j.entries){let full=join(j.path,f.name);h+='<div class="file" onclick="'+(f.dir?`loadDir('${full.replaceAll("'","\\'")}')`:`openFile('${full.replaceAll("'","\\'")}')`)+'"><span>'+(f.dir?'📁':'📄')+'</span><span class="fname">'+esc(f.name)+'</span><span class="fsize">'+(f.dir?'DIR':f.size+' B')+'</span></div>'}$('files').innerHTML=h||'<div class="file"><span class="muted">Empty directory</span></div>'}
function goUp(){let p=$('path').value||'/';if(p=='/')return;let x=p.replace(/\/$/,'').lastIndexOf('/');loadDir(x<=0?'/':p.substring(0,x))}
async function openFile(path){let r=await fetch('/dev/file?path='+encodeURIComponent(path));let j=await r.json();if(j.error){alert(j.error);return} $('editname').textContent=path;$('editor').value=j.content}
async function saveFile(){let path=$('editname').textContent;if(!path||path=='No file selected')return;let body='path='+encodeURIComponent(path)+'&content='+encodeURIComponent($('editor').value);let r=await fetch('/dev/file',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body});let j=await r.json();if(!j.ok)alert(j.error||'Save failed');else{$('editname').textContent=path+'  ✓ saved';info()}}
function closeEditor(){$('editname').textContent='No file selected';$('editor').value=''}
$('cmd').addEventListener('keydown',e=>{if(e.key==='Enter')runCmd()});info();loadDir('/');setInterval(info,2000);$('cmd').focus();
</script></body></html>)HTML";
  websiteServer.send(200, "text/html; charset=utf-8", html);
}

void handleWebDevExplorer() {
  if (!webDevEnabled) { websiteServer.send(404, "application/json", "{\"error\":\"WebDev disabled\"}"); return; }
  String path = websiteServer.hasArg("path") ? websiteServer.arg("path") : "/";
  path.trim();
  if (!path.length()) path = "/";
  path = resolvePathFlexible(path);
  if (!path.startsWith("/")) path = "/" + path;
  File dir = LittleFS.open(path, "r");
  if (!dir || !dir.isDirectory()) {
    if (dir) dir.close();
    websiteServer.send(404, "application/json", "{\"error\":\"Directory not found\"}");
    return;
  }
  String json = "{\"path\":\"" + jsonEscape(path) + "\",\"entries\":[";
  bool first = true;
  File f = dir.openNextFile();
  while (f) {
    String name = String(f.name());
    int slash = name.lastIndexOf('/');
    if (slash >= 0) name = name.substring(slash + 1);
    if (!first) json += ",";
    first = false;
    json += "{\"name\":\"" + jsonEscape(name) + "\",\"dir\":" + String(f.isDirectory() ? "true" : "false");
    if (!f.isDirectory()) json += ",\"size\":" + String((unsigned long)f.size());
    else json += ",\"size\":0";
    json += "}";
    f.close();
    f = dir.openNextFile();
  }
  dir.close();
  json += "]}";
  websiteServer.send(200, "application/json; charset=utf-8", json);
}

void handleWebDevFile() {
  if (!webDevEnabled) { websiteServer.send(404, "application/json", "{\"error\":\"WebDev disabled\"}"); return; }
  if (websiteServer.method() == HTTP_GET) {
    if (!websiteServer.hasArg("path")) { websiteServer.send(400, "application/json", "{\"error\":\"missing path\"}"); return; }
    String path = resolvePathFlexible(websiteServer.arg("path"));
    if (!path.startsWith("/")) path = "/" + path;
    File f = LittleFS.open(path, "r");
    if (!f || f.isDirectory()) {
      if (f) f.close();
      websiteServer.send(404, "application/json", "{\"error\":\"File not found or is a directory\"}");
      return;
    }
    String content = "";
    const size_t maxWebEdit = 16384;
    while (f.available() && content.length() < maxWebEdit) content += (char)f.read();
    f.close();
    websiteServer.send(200, "application/json; charset=utf-8", "{\"path\":\"" + jsonEscape(path) + "\",\"content\":\"" + jsonEscape(content) + "\"}");
    return;
  }
  if (websiteServer.method() == HTTP_POST) {
    if (!websiteServer.hasArg("path") || !websiteServer.hasArg("content")) { websiteServer.send(400, "application/json", "{\"error\":\"missing path or content\"}"); return; }
    String path = resolvePathFlexible(websiteServer.arg("path"));
    if (!path.startsWith("/")) path = "/" + path;
    int slash = path.lastIndexOf('/');
    if (slash > 0) {
      String parent = path.substring(0, slash);
      if (!LittleFS.exists(parent)) { websiteServer.send(404, "application/json", "{\"error\":\"parent directory not found\"}"); return; }
    }
    String content = websiteServer.arg("content");
    if (content.length() > EDITOR_MAX_BYTES) { websiteServer.send(413, "application/json", "{\"error\":\"file too large\"}"); return; }
    File f = LittleFS.open(path, "w");
    if (!f) { websiteServer.send(500, "application/json", "{\"error\":\"save failed\"}"); return; }
    f.print(content); f.close();
    websiteServer.send(200, "application/json", "{\"ok\":true}");
    return;
  }
  websiteServer.send(405, "application/json", "{\"error\":\"method not allowed\"}");
}

void handleWebDevInfo() {
  if (!webDevEnabled) { websiteServer.send(404, "text/plain", "WebDev disabled"); return; }
  String json = "{\"system\":\"" + jsonEscape(webDevSystemInfo()) + "\",\"wifi\":\"" + jsonEscape(webDevWifiInfo()) + "\",\"bluetooth\":\"";
  json += bleKeyboardConnected ? "Connected" : "Disconnected";
  json += "\\nDevices: " + String(bleDeviceCount);
  json += "\",\"filesystem\":\"LittleFS total: " + String((unsigned long)LittleFS.totalBytes()) + " B\\nUsed: " + String((unsigned long)LittleFS.usedBytes()) + " B\",\"services\":\"Website: ";
  json += websiteServerRunning ? "running" : "stopped";
  json += "\\nWebDev: "; json += webDevEnabled ? "enabled" : "disabled";
  json += "\"}";
  websiteServer.send(200, "application/json; charset=utf-8", json);
}

void handleWebDevTerminal() {
  if (!webDevEnabled) { websiteServer.send(404, "text/plain", "WebDev disabled"); return; }
  if (!websiteServer.hasArg("cmd")) { websiteServer.send(400, "application/json", "{\"error\":\"missing cmd\"}"); return; }
  String cmd = websiteServer.arg("cmd"); cmd.trim();
  if (!cmd.length()) { websiteServer.send(200, "application/json", "{\"output\":\"\"}"); return; }
  // WebDev uses ordinary HTTP on the LAN: never accept API secrets here.
  String low = cmd;
  low.toLowerCase();
  if (low.startsWith("minios openai key ") || low.startsWith("minios gemini key ") ||
      low.startsWith("minios groq key ")) {
    websiteServer.send(403, "application/json", "{\"error\":\"Set API keys on the device terminal, not via WebDev HTTP\"}");
    return;
  }
  int before = terminalOutputCount;
  executeCommand(cmd);
  String output = "# " + cmd + "\n";
  for (int i = before; i < terminalOutputCount; ++i) {
    output += terminalOutput[i];
    if (i + 1 < terminalOutputCount) output += "\n";
  }
  String json = "{\"output\":\"" + jsonEscape(output) + "\"}";
  websiteServer.send(200, "application/json; charset=utf-8", json);
}

void handleWebDevTerminalClear() {
  if (!webDevEnabled) { websiteServer.send(404, "text/plain", "WebDev disabled"); return; }
  terminalClear();
  websiteServer.send(200, "application/json", "{\"ok\":true}");
}

void handleWebDevVersion() {
  if (!webDevEnabled) { websiteServer.send(404, "text/plain", "WebDev disabled"); return; }
  websiteServer.send(200, "application/json", "{\"version\":" + String(websiteContentVersion) + "}");
}

void configureWebDevRoutes() {
  websiteServer.on("/dev/info", HTTP_GET, handleWebDevInfo);
  websiteServer.on("/dev/terminal", HTTP_POST, handleWebDevTerminal);
  websiteServer.on("/dev/terminal/clear", HTTP_POST, handleWebDevTerminalClear);
  websiteServer.on("/dev/version", HTTP_GET, handleWebDevVersion);
  websiteServer.on("/dev/explorer", HTTP_GET, handleWebDevExplorer);
  websiteServer.on("/dev/file", HTTP_GET, handleWebDevFile);
  websiteServer.on("/dev/file", HTTP_POST, handleWebDevFile);
}

void startWebsiteServer() {
  if (websiteServerRunning) { terminalPrint("website server already running"); return; }
  if (WiFi.status() != WL_CONNECTED) { terminalPrint("website: WiFi not connected"); return; }
  if (!webDevEnabled && !LittleFS.exists("/website/index.html")) { terminalPrint("website: create a page first"); return; }
  websiteServer.on("/", HTTP_GET, handleWebsiteRoot);
  configureWebDevRoutes();
  websiteServer.onNotFound(handleWebsiteNotFound);
  websiteServer.begin();
  websiteServerRunning = true;
  terminalPrint("website server started");
  terminalPrint("http://" + WiFi.localIP().toString() + "/");
}

void stopWebsiteServer() {
  if (!websiteServerRunning) { terminalPrint("website server not running"); return; }
  websiteServer.stop();
  websiteServerRunning = false;
  terminalPrint("website server stopped");
}

String htmlEscape(String text) {
  text.replace("&", "&amp;");
  text.replace("<", "&lt;");
  text.replace(">", "&gt;");
  text.replace("\"", "&quot;");
  return text;
}

bool copyLittleFsFile(const String &src, const String &dst) {
  File in = LittleFS.open(src, "r");
  if (!in || in.isDirectory()) { if (in) in.close(); return false; }
  File out = LittleFS.open(dst, "w");
  if (!out) { in.close(); return false; }
  uint8_t buf[256];
  while (in.available()) {
    size_t n = in.read(buf, sizeof(buf));
    if (!n || out.write(buf, n) != n) { in.close(); out.close(); return false; }
  }
  in.close(); out.close();
  return true;
}

void cmdWebsiteFiles() {
  if (!LittleFS.exists("/website")) { terminalPrint("website directory empty"); return; }
  terminalPrint("/website:");
  File d = LittleFS.open("/website", "r");
  if (!d || !d.isDirectory()) { if (d) d.close(); terminalPrint("website: directory error"); return; }
  File f = d.openNextFile();
  while (f) {
    String n = String(f.name());
    terminalPrint((f.isDirectory() ? "<DIR> " : "      ") + n + (f.isDirectory() ? "" : " " + String((unsigned long)f.size())));
    f.close();
    f = d.openNextFile();
  }
  d.close();
  if (LittleFS.exists("/website/assets")) {
    terminalPrint("/website/assets:");
    File a = LittleFS.open("/website/assets", "r");
    if (a && a.isDirectory()) {
      File af=a.openNextFile();
      while (af) {
        String n=String(af.name());
        terminalPrint("      "+n+" "+String((unsigned long)af.size()));
        af.close(); af=a.openNextFile();
      }
    }
    if (a) a.close();
  }
}

void cmdWebsiteAsset(const String &arg) {
  String src = arg; src.trim();
  if (!src.length()) { terminalPrint("website asset <file>"); return; }
  String local = resolvePathFlexible(src);
  if (!LittleFS.exists(local)) {
    String candidate = String("/packages/") + src;
    candidate.trim();
    if (LittleFS.exists(candidate + ".pkg")) local = candidate + ".pkg";
    else { terminalPrint("website asset: file not found"); return; }
  }
  int slash = local.lastIndexOf('/');
  String name = slash >= 0 ? local.substring(slash + 1) : local;
  if (name.endsWith(".pkg")) name = name.substring(0, name.length() - 4);
  if (!name.length()) { terminalPrint("website asset: invalid filename"); return; }
  if (!LittleFS.exists("/website")) LittleFS.mkdir("/website");
  if (!LittleFS.exists("/website/assets")) LittleFS.mkdir("/website/assets");
  String dst = "/website/assets/" + name;
  terminalPrint(copyLittleFsFile(local, dst) ? "website asset added: " + dst : "website asset: copy failed");
}

void cmdWebsiteCss(const String &textArg) {
  String css = textArg; css.trim();
  if (!css.length()) { terminalPrint("website css <text>"); return; }
  if (!LittleFS.exists("/website")) LittleFS.mkdir("/website");
  File f = LittleFS.open("/website/style.css", "w");
  if (!f) { terminalPrint("website css: failed"); return; }
  f.print(css); f.close();
  terminalPrint("website css created: /website/style.css");
}

void cmdWebsiteHtml(const String &textArg) {
  String html = textArg;
  html.trim();
  if (!html.length()) { terminalPrint("website html <text>"); return; }
  if (!LittleFS.exists("/website")) LittleFS.mkdir("/website");
  File f = LittleFS.open("/website/index.html", "w");
  if (!f) { terminalPrint("website html: failed"); return; }
  f.print(html);
  f.close();
  ++websiteContentVersion;
  websiteLoad();
  terminalPrint("website html created: /website/index.html");
}

void cmdWebsiteJs(const String &textArg) {
  String js = textArg;
  js.trim();
  if (!js.length()) { terminalPrint("website js <text>"); return; }
  if (!LittleFS.exists("/website")) LittleFS.mkdir("/website");
  File f = LittleFS.open("/website/script.js", "w");
  if (!f) { terminalPrint("website js: failed"); return; }
  f.print(js);
  f.close();
  ++websiteContentVersion;
  terminalPrint("website js created: /website/script.js");
}

void cmdWebsiteImage(String args) {
  args.trim();
  if (!args.length()) {
    terminalPrint("website image <file> [name]");
    return;
  }

  int sp = args.indexOf(' ');
  String src = sp >= 0 ? args.substring(0, sp) : args;
  String name = sp >= 0 ? args.substring(sp + 1) : "";
  src.trim();
  name.trim();

  String local = resolvePathFlexible(src);
  if (!LittleFS.exists(local)) {
    terminalPrint("website image: file not found: " + src);
    return;
  }

  File check = LittleFS.open(local, "r");
  if (!check || check.isDirectory()) {
    if (check) check.close();
    terminalPrint("website image: not a file");
    return;
  }
  size_t bytes = check.size();
  check.close();

  int slash = local.lastIndexOf('/');
  String defaultName = slash >= 0 ? local.substring(slash + 1) : local;
  if (!name.length()) name = defaultName;
  int nameSlash = name.lastIndexOf('/');
  if (nameSlash >= 0) name = name.substring(nameSlash + 1);
  if (!name.length() || name.indexOf("..") >= 0) {
    terminalPrint("website image: invalid filename");
    return;
  }

  if (!LittleFS.exists("/website")) LittleFS.mkdir("/website");
  if (!LittleFS.exists("/website/assets")) LittleFS.mkdir("/website/assets");

  String dst = "/website/assets/" + name;
  if (!copyLittleFsFile(local, dst)) {
    terminalPrint("website image: copy failed");
    return;
  }

  terminalPrint("website image added: " + dst);
  terminalPrint("bytes=" + String((unsigned long)bytes));
}

void cmdWebsiteHomeImage(String args) {
  args.trim();
  if (!args.length()) {
    terminalPrint("website homeimage <file> [name]");
    return;
  }

  int sp = args.indexOf(' ');
  String src = sp >= 0 ? args.substring(0, sp) : args;
  String name = sp >= 0 ? args.substring(sp + 1) : "";
  src.trim();
  name.trim();

  String local = resolvePathFlexible(src);
  if (!LittleFS.exists(local)) {
    terminalPrint("website homeimage: file not found: " + src);
    return;
  }

  File check = LittleFS.open(local, "r");
  if (!check || check.isDirectory()) {
    if (check) check.close();
    terminalPrint("website homeimage: not a file");
    return;
  }
  check.close();

  int slash = local.lastIndexOf('/');
  String defaultName = slash >= 0 ? local.substring(slash + 1) : local;
  if (!name.length()) name = defaultName;
  int nameSlash = name.lastIndexOf('/');
  if (nameSlash >= 0) name = name.substring(nameSlash + 1);

  if (!name.length() || name.indexOf("..") >= 0) {
    terminalPrint("website homeimage: invalid filename");
    return;
  }

  if (!LittleFS.exists("/website")) LittleFS.mkdir("/website");
  if (!LittleFS.exists("/website/assets")) LittleFS.mkdir("/website/assets");

  String dst = "/website/assets/" + name;
  if (!copyLittleFsFile(local, dst)) {
    terminalPrint("website homeimage: copy failed");
    return;
  }

  // Create or update the home page so the image is immediately visible.
  String html;
  if (LittleFS.exists("/website/index.html")) {
    File f = LittleFS.open("/website/index.html", "r");
    if (f) { html = f.readString(); f.close(); }
  }

  if (!html.length()) {
    html = "<!doctype html><html><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>MiniOS Website</title></head><body><h1>MiniOS Website</h1></body></html>";
  }

  String imgTag = "<img src=\"/assets/" + name + "\" style=\"max-width:100%;height:auto;display:block;margin:16px auto;\">";
  int bodyEnd = html.indexOf("</body>");
  if (bodyEnd >= 0) {
    html = html.substring(0, bodyEnd) + imgTag + html.substring(bodyEnd);
  } else {
    html += imgTag;
  }

  File out = LittleFS.open("/website/index.html", "w");
  if (!out) {
    terminalPrint("website homeimage: cannot update index.html");
    return;
  }
  out.print(html);
  out.close();

  websiteLoad();
  terminalPrint("home image added: /assets/" + name);
  terminalPrint("homepage updated: /website/index.html");
}

// ========================= CHATGPT / WEBSITE AI =========================
volatile bool websiteAILoading = false;
volatile bool websiteAITaskDone = false;
volatile int websiteAIPhase = 0;
volatile int websiteAIHttpCode = 0;
String websiteAIRequest = "";
String websiteAIKey = "";
String websiteAIResponse = "";
String websiteAIError = "";
String websiteAILiveText = "";
String websiteAILivePreview = "";
bool websiteAIChatMode = false;
String aiChatLastQuestion = "";
String aiChatLastAnswer = "";
unsigned long websiteAIStartedAt = 0;
unsigned long websiteAILastDrawMs = 0;
TaskHandle_t websiteAITaskHandle = nullptr;
unsigned long websiteAILastFrameMs = 0;
int websiteAILoadFrame = 0;
bool websiteAILoadScreenInitialized = false;

const char *websiteAIPhaseText[] = {
  "Checking WiFi",
  "Reading website files",
  "Preparing AI request",
  "Resolving OpenAI",
  "Connecting to OpenAI",
  "Waiting for ChatGPT",
  "Receiving response",
  "Applying website changes",
  "Finishing"
};

String websiteAIExtractJsonString(const String &json, const String &key) {
  String needle = "\"" + key + "\"";
  int p = json.indexOf(needle);
  if (p < 0) return "";
  p = json.indexOf(':', p + needle.length());
  if (p < 0) return "";
  while (p + 1 < (int)json.length() && (json[p + 1] == ' ' || json[p + 1] == '\n' || json[p + 1] == '\r' || json[p + 1] == '\t')) ++p;
  if (p + 1 >= (int)json.length() || json[p + 1] != '"') return "";
  int start = p + 2;
  String out;
  bool esc = false;
  for (int i = start; i < (int)json.length(); ++i) {
    char c = json[i];
    if (esc) {
      if (c == 'n') out += '\n';
      else if (c == 'r') out += '\r';
      else if (c == 't') out += '\t';
      else if (c == '"') out += '"';
      else if (c == '\\') out += '\\';
      else if (c == 'u' && i + 4 < (int)json.length()) {
        int h = 0;
        for (int k = 1; k <= 4; ++k) {
          char hc = json[i + k];
          int v = (hc >= '0' && hc <= '9') ? hc - '0' :
                  (hc >= 'a' && hc <= 'f') ? hc - 'a' + 10 :
                  (hc >= 'A' && hc <= 'F') ? hc - 'A' + 10 : -1;
          if (v < 0) { h = -1; break; }
          h = (h << 4) | v;
        }
        if (h >= 0 && h < 128) out += (char)h;
        else if (h >= 0) out += '?';
        i += 4;
      } else out += c;
      esc = false;
    } else if (c == '\\') {
      esc = true;
    } else if (c == '"') {
      return out;
    } else {
      out += c;
    }
  }
  return "";
}

// Shared live output preview. This shows generated text, NOT hidden reasoning.
// Keep the TFT snapshot bounded to conserve ESP32-C6 heap.
void resetWebsiteAILiveText() {
  if (websiteAIDataMutex) xSemaphoreTake(websiteAIDataMutex, portMAX_DELAY);
  websiteAILiveText = "";
  websiteAILivePreview = "";
  if (websiteAIDataMutex) xSemaphoreGive(websiteAIDataMutex);
}

void appendWebsiteAILiveText(const String &fragment) {
  if (!fragment.length()) return;
  if (websiteAIDataMutex) xSemaphoreTake(websiteAIDataMutex, portMAX_DELAY);
  const size_t maxSummary = 1200;
  const size_t maxPreview = 560;
  if (websiteAILiveText.length() < maxSummary) {
    size_t remaining = maxSummary - websiteAILiveText.length();
    websiteAILiveText += fragment.substring(0, remaining);
  }
  websiteAILivePreview += fragment;
  if (websiteAILivePreview.length() > maxPreview) {
    websiteAILivePreview.remove(0, websiteAILivePreview.length() - maxPreview);
  }
  if (websiteAIDataMutex) xSemaphoreGive(websiteAIDataMutex);
}

String websiteAILivePreviewSnapshot() {
  if (websiteAIDataMutex) xSemaphoreTake(websiteAIDataMutex, portMAX_DELAY);
  String copy = websiteAILivePreview;
  if (websiteAIDataMutex) xSemaphoreGive(websiteAIDataMutex);
  return copy;
}

String websiteAILiveTextSnapshot() {
  if (websiteAIDataMutex) xSemaphoreTake(websiteAIDataMutex, portMAX_DELAY);
  String copy = websiteAILiveText;
  if (websiteAIDataMutex) xSemaphoreGive(websiteAIDataMutex);
  return copy;
}

int websiteAIReadSocketByte(WiFiClientSecure &client, uint32_t idleTimeoutMs = OPENAI_IDLE_TIMEOUT_MS) {
  uint32_t started = millis();
  while (true) {
    if (client.available() > 0) return client.read();
    if (!client.connected()) return -1;
    if (millis() - started >= idleTimeoutMs) return -1;
    delay(2); // Keep the main TFT loop and network stack responsive.
  }
}

bool websiteAIReadSocketLine(WiFiClientSecure &client, String &out,
                             uint32_t idleTimeoutMs = OPENAI_IDLE_TIMEOUT_MS) {
  out = "";
  uint32_t started = millis();
  while (millis() - started < idleTimeoutMs) {
    int c = websiteAIReadSocketByte(client, idleTimeoutMs);
    if (c < 0) return out.length() > 0;
    if (c == '\n') {
      if (out.endsWith("\r")) out.remove(out.length() - 1);
      return true;
    }
    out += (char)c;
    if (out.length() > 20000) return false;
  }
  return out.length() > 0;
}

// Handles HTTP chunked transfer encoding, which is commonly used for SSE.
class WebsiteAIHttpBodyReader {
public:
  WiFiClientSecure &socket;
  bool chunked;
  bool done;
  bool afterChunk;
  long contentRemaining;
  unsigned long chunkRemaining;

  WebsiteAIHttpBodyReader(WiFiClientSecure &s, bool isChunked, long contentLength)
    : socket(s), chunked(isChunked), done(false), afterChunk(false),
      contentRemaining(contentLength), chunkRemaining(0) {}

  int readByte() {
    if (done) return -1;
    if (!chunked) {
      if (contentRemaining == 0) { done = true; return -1; }
      int c = websiteAIReadSocketByte(socket);
      if (c < 0) { done = true; return -1; }
      if (contentRemaining > 0) --contentRemaining;
      return c;
    }
    if (chunkRemaining == 0) {
      if (afterChunk) {
        int cr = websiteAIReadSocketByte(socket);
        int lf = websiteAIReadSocketByte(socket);
        if (cr < 0 || lf < 0) { done = true; return -1; }
        afterChunk = false;
      }
      String sizeLine;
      if (!websiteAIReadSocketLine(socket, sizeLine)) { done = true; return -1; }
      int semicolon = sizeLine.indexOf(';');
      if (semicolon >= 0) sizeLine = sizeLine.substring(0, semicolon);
      sizeLine.trim();
      char *endPtr = nullptr;
      unsigned long size = strtoul(sizeLine.c_str(), &endPtr, 16);
      if (endPtr == sizeLine.c_str()) { done = true; return -1; }
      if (size == 0) {
        String trailer;
        while (websiteAIReadSocketLine(socket, trailer)) if (!trailer.length()) break;
        done = true;
        return -1;
      }
      chunkRemaining = size;
    }
    int c = websiteAIReadSocketByte(socket);
    if (c < 0) { done = true; return -1; }
    --chunkRemaining;
    if (chunkRemaining == 0) afterChunk = true;
    return c;
  }

  bool readLine(String &out) {
    out = "";
    while (true) {
      int c = readByte();
      if (c < 0) return out.length() > 0;
      if (c == '\n') {
        if (out.endsWith("\r")) out.remove(out.length() - 1);
        return true;
      }
      out += (char)c;
      if (out.length() > 20000) { done = true; return false; }
    }
  }
};

// Extract one balanced JSON object/array from a JSON fragment, respecting quoted strings.
String websiteAIExtractContainer(const String &src, int start, char openChar, char closeChar) {
  if (start < 0 || start >= (int)src.length() || src[start] != openChar) return "";
  int depth = 0;
  bool inString = false;
  bool escaped = false;
  for (int i = start; i < (int)src.length(); ++i) {
    char c = src[i];
    if (inString) {
      if (escaped) escaped = false;
      else if (c == '\\') escaped = true;
      else if (c == '"') inString = false;
      continue;
    }
    if (c == '"') inString = true;
    else if (c == openChar) ++depth;
    else if (c == closeChar) {
      --depth;
      if (depth == 0) return src.substring(start, i + 1);
    }
  }
  return "";
}

bool websiteAIJsonBoolTrue(const String &json, const String &key) {
  int p = json.indexOf("\"" + key + "\"");
  if (p < 0) return false;
  p = json.indexOf(':', p + key.length() + 2);
  if (p < 0) return false;
  ++p;
  while (p < (int)json.length() && (json[p] == ' ' || json[p] == '\r' || json[p] == '\n' || json[p] == '\t')) ++p;
  return json.substring(p, p + 4) == "true";
}

bool websiteAIClockReady() {
  // Verified TLS requires an approximately correct date for CA expiry checks.
  if (time(nullptr) >= 1704067200) return true;
  configTime(0, 0, "pool.ntp.org", "time.nist.gov");
  for (int i = 0; i < 40; ++i) {
    if (time(nullptr) >= 1704067200) return true;
    delay(250);
  }
  return false;
}

int websiteAIOpenAIStreamRequest(const String &apiKey, const String &systemPrompt,
                                 const String &userPrompt, String &answer, bool chatMode) {
  answer = "";
  if (!websiteAIClockReady()) {
    websiteAIError = "Clock sync failed (needed for HTTPS)";
    return -110;
  }

  websiteAIPhase = 4;
  WiFiClientSecure client;
  // Verify OpenAI's server certificate; NEVER transmit a key via setInsecure().
  // Requires an Arduino-ESP32 core with the built-in Mozilla CA bundle (3.x).
  client.useBuiltinCACertBundle();
  client.setTimeout(1000);
  if (!client.connect(OPENAI_API_HOST, 443)) {
    websiteAIError = "Secure TLS connection to OpenAI failed";
    return -1;
  }

  String body;
  body.reserve(systemPrompt.length() + userPrompt.length() + 260);
  body = "{\"model\":\"" OPENAI_MODEL "\",\"stream\":true,\"store\":false,\"max_output_tokens\":";
  body += (chatMode ? "750" : "8000");
  body += ",\"instructions\":\"" + jsonEscape(systemPrompt) + "\",\"input\":\"";
  body += jsonEscape(userPrompt);
  body += "\"}";

  client.print(String("POST ") + OPENAI_API_PATH + " HTTP/1.1\r\n");
  client.print(String("Host: ") + OPENAI_API_HOST + "\r\n");
  client.print(String("Authorization: Bearer ") + apiKey + "\r\n");
  client.print("Content-Type: application/json\r\n");
  client.print("Accept: text/event-stream\r\n");
  client.print("Accept-Encoding: identity\r\n");
  client.print("Connection: close\r\n");
  client.print(String("Content-Length: ") + String(body.length()) + "\r\n\r\n");
  client.print(body);

  String statusLine;
  if (!websiteAIReadSocketLine(client, statusLine, 60000UL)) {
    websiteAIError = "No HTTP response from OpenAI";
    client.stop();
    return -1;
  }
  int firstSpace = statusLine.indexOf(' ');
  int code = (firstSpace >= 0) ? statusLine.substring(firstSpace + 1, firstSpace + 4).toInt() : 0;
  bool chunked = false;
  long contentLength = -1;
  String header;
  while (websiteAIReadSocketLine(client, header, 60000UL)) {
    if (!header.length()) break;
    String lower = header;
    lower.toLowerCase();
    if (lower.startsWith("transfer-encoding:") && lower.indexOf("chunked") >= 0) chunked = true;
    else if (lower.startsWith("content-length:")) {
      int colon = header.indexOf(':');
      contentLength = header.substring(colon + 1).toInt();
    }
  }

  WebsiteAIHttpBodyReader stream(client, chunked, contentLength);
  if (code < 200 || code >= 300) {
    String errorBody;
    while (errorBody.length() < 1400) {
      int c = stream.readByte();
      if (c < 0) break;
      errorBody += (char)c;
    }
    String message = websiteAIExtractJsonString(errorBody, "message");
    websiteAIError = message.length() ? message : String("OpenAI HTTP ") + code;
    client.stop();
    return code ? code : -1;
  }

  websiteAIPhase = 5;
  String line;
  bool completed = false;
  while (stream.readLine(line)) {
    if (!line.startsWith("data:")) continue;
    String data = line.substring(5);
    data.trim();
    if (!data.length() || data == "[DONE]") continue;

    String type = websiteAIExtractJsonString(data, "type");
    if (type == "response.failed" || type == "error") {
      String message = websiteAIExtractJsonString(data, "message");
      websiteAIError = message.length() ? message : "OpenAI response failed";
      client.stop();
      return -108;
    }
    if (type == "response.incomplete") {
      websiteAIError = "OpenAI response incomplete (output token limit)";
      client.stop();
      return -109;
    }
    if (type == "response.completed") {
      completed = true;
      break;
    }
    if (type == "response.output_text.delta") {
      String delta = websiteAIExtractJsonString(data, "delta");
      if (answer.length() + delta.length() > OPENAI_MAX_RESPONSE_BYTES) {
        websiteAIError = "OpenAI answer exceeded MiniOS memory limit";
        client.stop();
        return -107;
      }
      answer += delta;
      appendWebsiteAILiveText(delta);
      websiteAIPhase = 6;
    }
    delay(0);
  }
  client.stop();

  if (!completed) {
    websiteAIError = "OpenAI stream ended before completion";
    return -111;
  }
  if (!answer.length()) {
    websiteAIError = "OpenAI returned no text";
    return -105;
  }
  return code;
}

String readWebsiteFileForAI(const String &path) {
  if (!LittleFS.exists(path)) return "";
  File f = LittleFS.open(path, "r");
  if (!f || f.isDirectory()) { if (f) f.close(); return ""; }
  String data;
  while (f.available() && data.length() < WEBSITE_AI_MAX_FILE_BYTES) data += (char)f.read();
  f.close();
  return data;
}

bool writeWebsiteAIFile(const String &path, const String &content) {
  if (content.length() > WEBSITE_AI_MAX_FILE_BYTES) return false;
  if (!LittleFS.exists("/website")) LittleFS.mkdir("/website");
  File f = LittleFS.open(path, "w");
  if (!f) return false;
  f.print(content);
  f.close();
  return true;
}

bool applyOpenAIWebsiteChanges(const String &answer) {
  const char *names[] = {"index.html", "style.css", "script.js"};
  String contents[3];
  bool present[3] = {false, false, false};
  bool changed = false;
  // Validate all returned blocks before modifying any existing file.
  for (int n = 0; n < 3; ++n) {
    String marker = "---FILE:" + String(names[n]) + "---";
    int start = answer.indexOf(marker);
    if (start < 0) continue;
    start += marker.length();
    while (start < (int)answer.length() && (answer[start] == '\n' || answer[start] == '\r')) ++start;
    int end = answer.indexOf("---END FILE---", start);
    if (end < 0) return false;
    contents[n] = answer.substring(start, end);
    contents[n].trim();
    if (!contents[n].length() || contents[n].length() > WEBSITE_AI_MAX_FILE_BYTES) return false;
    present[n] = true;
    changed = true;
  }
  if (changed) {
    for (int n = 0; n < 3; ++n) {
      if (present[n] && !writeWebsiteAIFile("/website/" + String(names[n]), contents[n])) return false;
    }
    ++websiteContentVersion;
    websiteLoad();
  }
  return changed;
}

void configureWebsiteAIDNS() {
  // Keep DNS independent from a potentially broken router-provided resolver.
  // lwIP stores DNS servers globally, so set two well-known public IPv4 resolvers.
  ip_addr_t dnsPrimary;
  ip_addr_t dnsSecondary;
  ipaddr_aton("8.8.8.8", &dnsPrimary);
  ipaddr_aton("1.1.1.1", &dnsSecondary);
  dns_setserver(0, &dnsPrimary);
  dns_setserver(1, &dnsSecondary);
}

bool resolveOpenAIHost(IPAddress &resolved) {
  // Try DHCP DNS first, then force reliable public DNS and retry.
  if (WiFi.hostByName(OPENAI_API_HOST, resolved) == 1) return true;

  configureWebsiteAIDNS();
  delay(100);

  for (int attempt = 0; attempt < 3; ++attempt) {
    if (WiFi.hostByName(OPENAI_API_HOST, resolved) == 1) return true;
    if (attempt < 2) delay(500);
  }
  return false;
}

void websiteAISetError(int code, const String &message) {
  websiteAIHttpCode = code;
  websiteAIError = message;
  websiteAITaskDone = true;
}

void runWebsiteAIRequest() {
  String prompt = websiteAIRequest;
  String openaiKey = websiteAIKey;
  websiteAIKey = "";
  bool chatMode = websiteAIChatMode;
  websiteAIResponse = "";
  websiteAIError = "";
  websiteAIHttpCode = 0;
  websiteAITaskDone = false;
  WiFi.setSleep(false);

  websiteAIPhase = 0;
  if (WiFi.status() != WL_CONNECTED) {
    websiteAISetError(-100, "WiFi disconnected");
    WiFi.setSleep(true);
    return;
  }

  String html, css, js;
  if (!chatMode) {
    websiteAIPhase = 1;
    if (!LittleFS.exists("/website/index.html")) {
      websiteAISetError(-101, "website index.html missing");
      WiFi.setSleep(true);
      return;
    }
    html = readWebsiteFileForAI("/website/index.html");
    css = readWebsiteFileForAI("/website/style.css");
    js = readWebsiteFileForAI("/website/script.js");
  }

  websiteAIPhase = 2;
  if (!chatMode && html.length() + css.length() + js.length() > 30000) {
    websiteAISetError(-102, "website is too large for one AI request");
    WiFi.setSleep(true);
    return;
  }

  String system;
  String user;
  if (chatMode) {
    system = "You are ChatGPT inside a small ESP32-C6 MiniOS handheld. "
      "Answer the user's questions accurately and helpfully. "
      "Keep answers concise and readable on a tiny screen. "
      "Do not invent device capabilities or claim to control hardware.";
    if (aiChatLastQuestion.length() && aiChatLastAnswer.length()) {
      user = "PREVIOUS USER: " + aiChatLastQuestion +
             "\nPREVIOUS ASSISTANT: " + aiChatLastAnswer + "\n\n";
    }
    user += "CURRENT USER: " + prompt;
  } else {
    system =
      "You are Pockety MiniOS WebDev AI. Modify an existing small static website. "
      "Return ONLY file blocks, no markdown and no explanation. "
      "Use exactly these blocks when a file must change: "
      "---FILE:index.html--- then the complete file then ---END FILE---; "
      "---FILE:style.css--- then the complete file then ---END FILE---; "
      "---FILE:script.js--- then the complete file then ---END FILE---. "
      "Only include files that actually need changes. Preserve existing functionality. "
      "Do not invent external dependencies or remote assets unless explicitly requested. "
      "The website runs from an ESP32-C6 LittleFS web server. Keep files reasonably small.";
    user = "USER REQUEST:\n" + prompt +
      "\n\nCURRENT index.html:\n" + html +
      "\n\nCURRENT style.css:\n" + css +
      "\n\nCURRENT script.js:\n" + js;
  }

  websiteAIPhase = 3;
  IPAddress resolved;
  if (!resolveOpenAIHost(resolved)) {
    websiteAISetError(-103, "DNS lookup failed for api.openai.com");
    WiFi.setSleep(true);
    return;
  }
  Serial.print("OpenAI DNS resolved: ");
  Serial.println(resolved.toString());

  String answer;
  int code = websiteAIOpenAIStreamRequest(openaiKey, system, user, answer, chatMode);
  openaiKey = "";
  websiteAIHttpCode = code;
  websiteAIResponse = answer;
  if (code < 200 || code >= 300) {
    if (!websiteAIError.length()) websiteAIError = String("OpenAI HTTP ") + code;
  }

  websiteAITaskDone = true;
  WiFi.setSleep(true);
}

void websiteAITask(void *parameter) {
  (void)parameter;
  runWebsiteAIRequest(); // Release all local String buffers before deleting task.
  vTaskDelete(nullptr);
}

void websiteAIAddDisplayLine(String *lines, int &lineCount, const String &line) {
  const int maxLines = 10;
  if (!line.length()) return;
  if (lineCount < maxLines) {
    lines[lineCount++] = line;
  } else {
    for (int i = 1; i < maxLines; ++i) lines[i - 1] = lines[i];
    lines[maxLines - 1] = line;
  }
}

void drawWebsiteAILoading() {
  if (!websiteAILoadScreenInitialized) {
    clearScreen();
    title(websiteAIChatMode ? "ChatGPT Chat" : "ChatGPT Web AI");
    tft.drawRoundRect(5, 72, 230, 158, 5, C_CYAN);
    websiteAILoadScreenInitialized = true;
  }

  if (millis() - websiteAILastFrameMs >= 110) {
    websiteAILastFrameMs = millis();
    ++websiteAILoadFrame;
  }

  // Refresh only changing areas, so the live summary remains readable without flashing.
  tft.fillRect(7, 36, 226, 32, C_BLACK);
  int phase = websiteAIPhase;
  if (phase < 0) phase = 0;
  if (phase > 8) phase = 8;
  tft.setTextSize(1);
  tft.setTextColor(C_WHITE);
  tft.setCursor(8, 39);
  tft.print(websiteAIPhaseText[phase]);

  unsigned long elapsedSeconds = (millis() - websiteAIStartedAt) / 1000UL;
  char elapsed[24];
  snprintf(elapsed, sizeof(elapsed), "Elapsed %02lu:%02lu",
           (unsigned long)(elapsedSeconds / 60UL), (unsigned long)(elapsedSeconds % 60UL));
  tft.setTextColor(C_CYAN);
  tft.setCursor(8, 53);
  tft.print(elapsed);
  drawLoadingSpinner(218, 48, websiteAILoadFrame);

  tft.fillRect(8, 76, 224, 14, C_BLACK);
  tft.setTextColor(C_YELLOW);
  tft.setCursor(11, 79);
  tft.print("LIVE ANSWER PREVIEW");

  tft.fillRect(8, 92, 224, 134, C_BLACK);
  String preview = websiteAILivePreviewSnapshot();
  preview.replace('\r', ' ');
  preview.replace('\n', ' ');
  while (preview.indexOf("  ") >= 0) preview.replace("  ", " ");
  preview.trim();

  String lines[10];
  int lineCount = 0;
  String currentLine;
  const int maxCharsPerLine = 34;
  for (int i = 0; i < (int)preview.length();) {
    while (i < (int)preview.length() && preview[i] == ' ') ++i;
    if (i >= (int)preview.length()) break;
    int wordStart = i;
    while (i < (int)preview.length() && preview[i] != ' ') ++i;
    String word = preview.substring(wordStart, i);
    while (word.length() > maxCharsPerLine) {
      if (currentLine.length()) {
        websiteAIAddDisplayLine(lines, lineCount, currentLine);
        currentLine = "";
      }
      websiteAIAddDisplayLine(lines, lineCount, word.substring(0, maxCharsPerLine));
      word.remove(0, maxCharsPerLine);
    }
    if (!word.length()) continue;
    if (!currentLine.length()) currentLine = word;
    else if (currentLine.length() + 1 + word.length() <= maxCharsPerLine) currentLine += " " + word;
    else {
      websiteAIAddDisplayLine(lines, lineCount, currentLine);
      currentLine = word;
    }
  }
  if (currentLine.length()) websiteAIAddDisplayLine(lines, lineCount, currentLine);

  tft.setTextColor(C_WHITE);
  if (!lineCount) {
    tft.setCursor(10, 96);
    tft.print("Waiting for ChatGPT's");
    tft.setCursor(10, 108);
    tft.print("response...");
  } else {
    int y = 95;
    for (int i = 0; i < lineCount; ++i) {
      tft.setCursor(10, y);
      tft.print(lines[i]);
      y += 12;
    }
  }

  tft.fillRect(5, 233, 230, 31, C_BLACK);
  tft.setTextColor(C_GREY);
  tft.setCursor(8, 237);
  tft.print("Live text from OpenAI API");
  tft.setCursor(8, 250);
  tft.print("Elapsed time - no reliable ETA");
}

void startWebsiteAITask() {
  websiteAITaskDone = false;
  websiteAIPhase = 0;
  websiteAIHttpCode = 0;
  websiteAIError = "";
  websiteAIResponse = "";
  resetWebsiteAILiveText();
  websiteAIStartedAt = millis();
  websiteAILastDrawMs = 0;
  websiteAILoadFrame = 0;
  websiteAILastFrameMs = 0;
  websiteAILoadScreenInitialized = false;
  websiteAILoading = true;
  screen = WEBSITE_AI_LOADING;
  drawWebsiteAILoading();

  BaseType_t result = xTaskCreate(
    websiteAITask,
    "WebDevAI",
    12288,
    nullptr,
    1,
    &websiteAITaskHandle
  );

  if (result != pdPASS) {
    websiteAILoading = false;
    websiteAIHttpCode = -104;
    websiteAIError = "could not create AI task (RAM)";
    websiteAIKey = "";
    screen = TERMINAL;
    terminalPrint(String(websiteAIChatMode ? "chat: " : "website ai: ") + websiteAIError);
    drawTerminal();
  }
}

void updateWebsiteAI() {
  if (!websiteAILoading) return;
  if (!websiteAITaskDone && millis() - websiteAILastDrawMs < 250UL) return;
  websiteAILastDrawMs = millis();
  drawWebsiteAILoading();
  if (!websiteAITaskDone) return;

  int code = websiteAIHttpCode;
  String answer = websiteAIResponse;
  String error = websiteAIError;
  bool chatMode = websiteAIChatMode;
  unsigned long elapsedSeconds = (millis() - websiteAIStartedAt) / 1000UL;
  char elapsed[24];
  snprintf(elapsed, sizeof(elapsed), "%02lu:%02lu",
           (unsigned long)(elapsedSeconds / 60UL), (unsigned long)(elapsedSeconds % 60UL));

  if (code >= 200 && code < 300 && !chatMode) {
    websiteAIPhase = 7;
    drawWebsiteAILoading();
    if (!answer.length()) {
      code = -105;
      error = "empty ChatGPT response";
    } else if (!applyOpenAIWebsiteChanges(answer)) {
      code = -106;
      error = "no valid file changes returned";
    }
  }

  websiteAIPhase = 8;
  drawWebsiteAILoading();
  delay(180);
  websiteAILoading = false;
  websiteAITaskDone = false;
  websiteAITaskHandle = nullptr;
  websiteAILoadScreenInitialized = false;
  screen = TERMINAL;

  String prefix = chatMode ? "chat: " : "website ai: ";
  if (code >= 200 && code < 300) {
    if (chatMode) {
      terminalPrint("ChatGPT:");
      terminalPrintMultiline(answer);
      terminalPrint("(completed in " + String(elapsed) + ")");
      aiChatLastQuestion = websiteAIRequest.substring(0, 1000);
      aiChatLastAnswer = answer.substring(0, 1500);
    } else {
      terminalPrint(prefix + "website updated in " + String(elapsed));
      if (websiteServerRunning) terminalPrint("refresh the website to see changes");
    }
  } else {
    if (code == -1) terminalPrint(prefix + "connection failed");
    else terminalPrint(prefix + "HTTP " + String(code));
    if (error.length()) terminalPrint(error);
    if (answer.length()) {
      String responsePreview = answer;
      if (responsePreview.length() > 220) responsePreview = responsePreview.substring(0, 220);
      terminalPrint(responsePreview);
    }
  }
  websiteAIRequest = "";
  websiteAIResponse = "";
  drawTerminal();
}

void cmdWebsiteAI(const String &request) {
  String prompt = request;
  prompt.trim();
  if (!prompt.length()) {
    terminalPrint("website ai <request>");
    terminalPrint("example: website ai make the background dark and add a green button");
    return;
  }
  String openaiKey = savedOpenAIApiKey();
  if (!openaiKey.length()) {
    terminalPrint("website ai: OpenAI API key not configured");
    terminalPrint("use: minios openai key <KEY>");
    return;
  }
  if (WiFi.status() != WL_CONNECTED) {
    terminalPrint("website ai: WiFi not connected");
    return;
  }
  if (!LittleFS.exists("/website/index.html")) {
    terminalPrint("website ai: no website exists");
    terminalPrint("create /website/index.html first");
    return;
  }
  if (websiteAILoading) {
    terminalPrint("website ai: request already running");
    return;
  }

  websiteAIRequest = prompt;
  websiteAIKey = openaiKey;
  websiteAIChatMode = false;
  startWebsiteAITask();
}

void cmdAIChat(const String &question) {
  String prompt = question;
  prompt.trim();
  if (!prompt.length()) {
    terminalPrint("chat <question> : ask ChatGPT");
    terminalPrint("chat clear : erase chat context from RAM");
    return;
  }
  if (prompt.equalsIgnoreCase("clear")) {
    if (websiteAILoading) { terminalPrint("chat: wait for current request"); return; }
    aiChatLastQuestion = "";
    aiChatLastAnswer = "";
    terminalPrint("chat history cleared");
    return;
  }
  if (websiteAILoading) { terminalPrint("chat: another AI request is running"); return; }
  if (WiFi.status() != WL_CONNECTED) { terminalPrint("chat: WiFi not connected"); return; }
  String key = savedOpenAIApiKey();
  if (!key.length()) {
    terminalPrint("chat: OpenAI API key not configured");
    terminalPrint("use: minios openai key <KEY>");
    return;
  }
  websiteAIRequest = prompt;
  websiteAIKey = key;
  websiteAIChatMode = true;
  startWebsiteAITask();
}


void cmdWebsite(String args) {
  args.trim();
  String low = args; low.toLowerCase();
  if (low == "" || low == "help") {
    terminalPrint("website create <text>");
    terminalPrint("website start");
    terminalPrint("website stop");
    terminalPrint("website status");
    terminalPrint("website show");
    terminalPrint("website files : list website files and assets");
    terminalPrint("website asset <file> : copy a local file into website/assets");
    terminalPrint("website image <file> [name] : copy local image into website/assets");
    terminalPrint("website homeimage <file> [name] : add local image to homepage");
    terminalPrint("website html <text> : create index.html");
    terminalPrint("website css <text> : create style.css");
    terminalPrint("website js <text> : create script.js");
    terminalPrint("website ai <request> : modify website with ChatGPT");
    terminalPrint("website url : show local website URL");
    return;
  }
  if (low == "start") { startWebsiteServer(); return; }
  if (low == "stop") { stopWebsiteServer(); return; }
  if (low == "status") {
    terminalPrint(websiteServerRunning ? "website: running" : "website: stopped");
    if (websiteServerRunning && WiFi.status() == WL_CONNECTED) terminalPrint("url=http://" + WiFi.localIP().toString() + "/");
    return;
  }
  if (low == "show") {
    if (!LittleFS.exists("/website/index.html")) { terminalPrint("no website created"); return; }
    terminalPrint("/website/index.html");
    terminalPrint(websiteTitle);
    terminalPrint(websiteBody);
    return;
  }
  if (low == "files") { cmdWebsiteFiles(); return; }
  if (low == "url") {
    if (WiFi.status() == WL_CONNECTED) terminalPrint("http://" + WiFi.localIP().toString() + "/");
    else terminalPrint("website: WiFi not connected");
    return;
  }
  if (low.startsWith("asset ")) { cmdWebsiteAsset(args.substring(6)); return; }
  if (low.startsWith("html ")) { cmdWebsiteHtml(args.substring(5)); return; }
  if (low.startsWith("css ")) { cmdWebsiteCss(args.substring(4)); return; }
  if (low.startsWith("js ")) { cmdWebsiteJs(args.substring(3)); return; }
  if (low.startsWith("ai ")) { cmdWebsiteAI(args.substring(3)); return; }
  if (low.startsWith("homeimage ")) { cmdWebsiteHomeImage(args.substring(10)); return; }
  if (low.startsWith("image ")) { cmdWebsiteImage(args.substring(6)); return; }
  if (low == "create" || low.startsWith("create ")) {
    String text = "Hello from MiniOS!";
    if (low.startsWith("create ")) {
      text = args.substring(7);
      text.trim();
      if (!text.length()) text = "Hello from MiniOS!";
    }
    if (!LittleFS.exists("/website")) LittleFS.mkdir("/website");
    File f = LittleFS.open("/website/index.html", "w");
    if (!f) { terminalPrint("website: cannot create file"); return; }
    websiteTitle = "MiniOS Website";
    websiteBody = text;
    String page = "<!doctype html><html><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>MiniOS Website</title></head><body><h1>MiniOS Website</h1><p>" + htmlEscape(text) + "</p></body></html>";
    f.print(page);
    f.close();
    ++websiteContentVersion;
    terminalPrint("website created: /website/index.html");
    if (websiteServerRunning) terminalPrint("server updated");
    return;
  }
  terminalPrint("unknown website command");
}

void initWiFiStorage() {
  wifiPrefsReady = wifiPrefs.begin("minios_wifi", false);
}

void initGroqStorage() {
  groqPrefsReady = groqPrefs.begin("minios_groq", false);
}

void saveGroqApiKey(const String &key) {
  if (!groqPrefsReady) return;
  groqPrefs.putString("key", key);
}

String savedGroqApiKey() {
  if (!groqPrefsReady) return String();
  return groqPrefs.getString("key", "");
}

void initOpenAIStorage() {
  openaiPrefsReady = openaiPrefs.begin("minios_openai", false);
}

void saveOpenAIApiKey(const String &key) {
  if (!openaiPrefsReady) return;
  openaiPrefs.putString("key", key);
}

String savedOpenAIApiKey() {
  return String(OPENAI_API_KEY);
}


void saveWiFiCredentials(const String &ssid, const String &password) {
  if (!wifiPrefsReady) return;
  wifiPrefs.putString("ssid", ssid);
  wifiPrefs.putString("pass", password);
}

String savedWiFiSSID() {
  if (!wifiPrefsReady) return String();
  return wifiPrefs.getString("ssid", "");
}

String savedWiFiPassword() {
  if (!wifiPrefsReady) return String();
  return wifiPrefs.getString("pass", "");
}

void clearSavedWiFi() {
  if (!wifiPrefsReady) return;
  wifiPrefs.remove("ssid");
  wifiPrefs.remove("pass");
}

void startSavedWiFi() {
  String ssid = savedWiFiSSID();
  String pass = savedWiFiPassword();
  if (!ssid.length()) return;
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  Serial.print("MiniOS: connecting to saved WiFi: ");
  Serial.println(ssid);
  WiFi.begin(ssid.c_str(), pass.c_str());
  lastWiFiReconnect = millis();
}

void scanWiFi() {
  WiFi.mode(WIFI_STA);
  WiFi.scanDelete();
  int rawCount = WiFi.scanNetworks(false, true);
  wifiCount = 0;
  wifiIndex = 0;

  for (int i = 0; i < rawCount && wifiCount < WIFI_MAX; ++i) {
    String ssid = WiFi.SSID(i);
    if (!ssid.length()) ssid = "<hidden>";

    int existing = -1;
    for (int j = 0; j < wifiCount; ++j) {
      if (wifiNames[j] == ssid) {
        existing = j;
        break;
      }
    }

    int rssi = WiFi.RSSI(i);
    if (existing >= 0) {
      // Keep only the strongest entry for an SSID/BSSID group.
      if (rssi > wifiRSSI[existing]) wifiRSSI[existing] = rssi;
    } else {
      wifiNames[wifiCount] = ssid;
      wifiRSSI[wifiCount] = rssi;
      ++wifiCount;
    }
  }
  WiFi.scanDelete();
}

void startAutoWiFiScan() {
  if (wifiScanPending) return;
  if (WiFi.status() == WL_CONNECTED) return;
  if (millis() - lastAutoWiFiScan < AUTO_SCAN_INTERVAL_MS) return;
  if (WiFi.scanComplete() == WIFI_SCAN_RUNNING) return;
  lastAutoWiFiScan = millis();
  WiFi.mode(WIFI_STA);
  int result = WiFi.scanNetworks(true, true);
  wifiScanPending = (result == WIFI_SCAN_RUNNING);
}

void pollAutoWiFiScan() {
  // Keep trying the saved network every 10 seconds after boot/disconnect.
  if (WiFi.status() != WL_CONNECTED && millis() - lastWiFiReconnect >= AUTO_SCAN_INTERVAL_MS) {
    String ssid = savedWiFiSSID();
    String pass = savedWiFiPassword();
    if (ssid.length() && !wifiScanPending) {
      WiFi.mode(WIFI_STA);
      WiFi.begin(ssid.c_str(), pass.c_str());
      lastWiFiReconnect = millis();
    }
  }

  // Only scan while disconnected; this avoids disrupting an active connection.
  if (!wifiScanPending) {
    startAutoWiFiScan();
    return;
  }

  int rawCount = WiFi.scanComplete();
  if (rawCount == WIFI_SCAN_RUNNING) return;
  if (rawCount < 0) {
    wifiScanPending = false;
    WiFi.scanDelete();
    return;
  }

  wifiCount = 0;
  wifiIndex = 0;
  for (int i = 0; i < rawCount && wifiCount < WIFI_MAX; ++i) {
    String ssid = WiFi.SSID(i);
    if (!ssid.length()) ssid = "<hidden>";
    int existing = -1;
    for (int j = 0; j < wifiCount; ++j) {
      if (wifiNames[j] == ssid) { existing = j; break; }
    }
    int rssi = WiFi.RSSI(i);
    if (existing >= 0) {
      if (rssi > wifiRSSI[existing]) wifiRSSI[existing] = rssi;
    } else {
      wifiNames[wifiCount] = ssid;
      wifiRSSI[wifiCount] = rssi;
      ++wifiCount;
    }
  }
  WiFi.scanDelete();
  wifiScanPending = false;
  if (screen == WIFI_LIST) drawWiFiList();
}


void drawWiFiList() {
  clearScreen();
  title("WiFi Networks");
  if (wifiCount <= 0) {
    tft.setTextSize(2);
    tft.setTextColor(C_MUTED);
    tft.setCursor(24, 77);
    tft.print("No networks");
    footer("LEFT=Back");
    return;
  }
  const int first = wifiIndex >= 5 ? wifiIndex - 4 : 0;
  for (int i = first; i < wifiCount && i < first + 5; ++i) {
    const int y = 41 + (i - first) * 42;
    const bool selected = i == wifiIndex;
    tft.fillRoundRect(7, y, 226, 38, 5, selected ? C_PANEL2 : C_PANEL);
    if (selected) tft.drawRoundRect(7, y, 226, 38, 5, C_ACCENT);
    tft.setTextSize(1);
    tft.setTextColor(selected ? C_WHITE : C_MUTED);
    tft.setCursor(14, y + 7);
    String ssid = wifiNames[i];
    if (ssid.length() > 25) ssid = ssid.substring(0, 25);
    tft.print(ssid);
    tft.setCursor(14, y + 22);
    tft.print(wifiRSSI[i]); tft.print(" dBm");
    int bars = wifiRSSI[i] >= -55 ? 4 : wifiRSSI[i] >= -65 ? 3 : wifiRSSI[i] >= -75 ? 2 : 1;
    for (int b = 0; b < 4; ++b) {
      int h = 3 + b * 3;
      tft.fillRect(195 + b * 8, y + 31 - h, 5, h, b < bars ? C_SUCCESS : C_DARKGREY);
    }
  }
  footer("UP/DOWN   OK=Connect");
}

void drawWiFiPassword() {
  clearScreen();
  title("WiFi Password");

  tft.setTextSize(1);
  tft.setTextColor(C_WHITE);
  tft.setCursor(6, 41);
  tft.print("SSID: ");
  String ssid = wifiNames[wifiIndex];
  if (ssid.length() > 32) ssid = ssid.substring(0, 32);
  tft.print(ssid);

  tft.setCursor(6, 55);
  tft.print("Password:");
  tft.fillRoundRect(6, 64, 228, 19, 3, C_DARKGREY);
  tft.setCursor(11, 70);
  for (size_t i = 0; i < wifiPassword.length() && i < 41; ++i) tft.print('*');

  // Show the currently selected character separately so uppercase/lowercase
  // and symbols cannot be confused while entering the password.
  const int charCountPreview = strlen(terminalKeyboard);
  if (terminalCharIndex < charCountPreview) {
    tft.fillRoundRect(204, 42, 28, 18, 3, C_BLUE);
    tft.setTextColor(C_YELLOW);
    tft.setCursor(215, 47);
    tft.print(terminalKeyboard[terminalCharIndex]);
  }

  const int cols = 10;
  const int cellW = 22;
  const int cellH = 16;
  const int gap = 1;
  const int gridW = cols * (cellW + gap) - gap;
  const int x0 = (240 - gridW) / 2;
  const int y0 = 88;
  const int count = strlen(terminalKeyboard);
  const int rows = (count + cols - 1) / cols;

  // Compact keyboard: 10 columns, small keys, fits completely on 240x280 portrait UI.
  for (int i = 0; i < count; ++i) {
    int row = i / cols;
    int col = i % cols;
    int x = x0 + col * (cellW + gap);
    int y = y0 + row * (cellH + gap);
    bool selected = (i == terminalCharIndex);

    if (selected) {
      tft.fillRoundRect(x, y, cellW, cellH, 2, C_BLUE);
      tft.setTextColor(C_WHITE);
    } else {
      tft.drawRoundRect(x, y, cellW, cellH, 2, C_DARKGREY);
      tft.setTextColor(C_GREY);
    }

    tft.setCursor(x + 8, y + 4);
    tft.print(terminalKeyboard[i]);
  }

  // Connect is a real final selection below the keyboard.
  bool connectSelected = (terminalCharIndex == count);
  int connectY = y0 + rows * (cellH + gap) + 2;
  tft.fillRoundRect(82, connectY, 116, 18, 3, connectSelected ? C_GREEN : C_DARKGREY);
  tft.setTextColor(connectSelected ? C_BLACK : C_GREY);
  tft.setCursor(113, connectY + 5);
  tft.print("CONNECT");

  tft.setTextColor(C_GREY);
  tft.setCursor(6, 226);
  tft.print("UP/DOWN=Move  OK=Use");
}

String wifiFailureReason() {
  wl_status_t st = WiFi.status();
  switch (st) {
    case WL_NO_SSID_AVAIL: return "network not found";
    case WL_CONNECT_FAILED: return "connection failed / wrong password";
    case WL_CONNECTION_LOST: return "connection lost";
    case WL_DISCONNECTED: return "disconnected";
    default: return "status=" + String((int)st);
  }
}

void drawLoadingSpinner(int cx, int cy, int frame) {
  const int r = 10;
  for (int i = 0; i < 8; ++i) {
    float a = (float)((i + frame) % 8) * 0.78539816339f;
    int x = cx + (int)(cos(a) * r);
    int y = cy + (int)(sin(a) * r);
    uint16_t c = (i == 0) ? C_GREEN : C_DARKGREY;
    tft.fillCircle(x, y, 2, c);
  }
}

void connectSelectedWiFi() {
  if (wifiIndex < 0 || wifiIndex >= wifiCount) return;

  // Keep the display awake while the connection screen is active.
  wakeDisplay();

  String ssid = wifiNames[wifiIndex];
  Serial.print("WiFi connect SSID=\"");
  Serial.print(ssid);
  Serial.print("\" password_length=");
  Serial.println(wifiPassword.length());

  clearScreen();
  title("Connecting");
  tft.setTextSize(1);
  tft.setTextColor(C_WHITE);
  tft.setCursor(8, 52);
  tft.print(ssid);

  WiFi.disconnect(false, false);
  delay(80);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(ssid.c_str(), wifiPassword.c_str());
  lastWiFiReconnect = millis();

  unsigned long start = millis();
  int frame = 0;
  while (WiFi.status() != WL_CONNECTED && millis() - start < 15000UL) {
    drawLoadingSpinner(120, 105, frame++);
    tft.setTextColor(C_GREY);
    tft.setCursor(72, 130);
    tft.print("Please wait ");
    tft.print((millis() - start) / 1000);
    tft.print("s   ");
    delay(140);
  }

  if (WiFi.status() == WL_CONNECTED) {
    saveWiFiCredentials(ssid, wifiPassword);
    // Reset the idle timer after the blocking connection attempt.
    // Otherwise the power-saving code can immediately dim/blank the TFT.
    lastActivityMs = millis();
    powerDimmed = false;
    powerDisplayOff = false;
    analogWrite(TFT_BL, map(userBrightness, 0, 100, 0, 255));
    showConnectionPopup("WiFi connected");
    Serial.println("WiFi connected and credentials saved.");
  } else {
    String why = wifiFailureReason();
    Serial.print("WiFi connection failed: ");
    Serial.println(why);
    tft.fillRect(5, 150, 270, 35, C_BLACK);
    tft.setTextColor(C_RED);
    tft.setCursor(8, 152);
    tft.print("Failed: ");
    tft.print(why);
    delay(1400);
  }

  screen = WIFI_STATUS;
  drawWiFiStatus();
}

void drawWiFiStatus() {
  clearScreen();
  title("WiFi Status");
  tft.setTextSize(2);
  if (WiFi.status() == WL_CONNECTED) {
    tft.setTextColor(C_GREEN);
    tft.setCursor(12, 55);
    tft.print("Connected");
    tft.setTextColor(C_WHITE);
    tft.setTextSize(1);
    tft.setCursor(12, 90);  tft.print("SSID: "); tft.print(WiFi.SSID());
    tft.setCursor(12, 94); tft.print("IP: "); tft.print(WiFi.localIP());
    tft.setCursor(12, 130); tft.print("RSSI: "); tft.print(WiFi.RSSI()); tft.print(" dBm");
  } else {
    tft.setTextColor(C_RED);
    tft.setCursor(12, 65);
    tft.print("Disconnected");
  }
  footer("LEFT/OK=Back");
}

// ========================= BLE KEYBOARD =========================
// BLE HID client for ESP32-C6. Uses NimBLE-Arduino 2.x APIs.

#define HID_SERVICE_UUID "1812"
#define HID_INPUT_UUID  "2A4D"
#define HID_BOOT_UUID   "2A22"

struct BLEKeyboardInfo {
  String name;
  NimBLEAddress address;
  bool keyboardCandidate;
};

#define BLE_MAX 8
BLEKeyboardInfo bleDevices[BLE_MAX];
NimBLEClient *bleClient = nullptr;
NimBLERemoteCharacteristic *bleInputChar = nullptr;
bool bleScanBusy = false;
bool bleScanStartedFromMenu = false;
bool bleKeyboardReady = false;
String bleLastError = "";

class KeyboardClientCallbacks : public NimBLEClientCallbacks {
  void onConnect(NimBLEClient *client) override {
    (void)client;
    bleKeyboardConnected = true;
  }
  void onDisconnect(NimBLEClient *client, int reason) override {
    (void)client;
    (void)reason;
    bleKeyboardConnected = false;
    bleInputChar = nullptr;
  }
  void onPassKeyEntry(NimBLEConnInfo &connInfo) override {
    // MiniOS has no numeric keypad for BLE pairing. Many keyboards use Just Works;
    // if a keyboard insists on a passkey, show it in Serial instead of silently failing.
    Serial.println("BLE keyboard requests a passkey; this keyboard may require pairing with another host first.");
  }
  void onConfirmPasskey(NimBLEConnInfo &connInfo, uint32_t passkey) override {
    (void)passkey;
    NimBLEDevice::injectConfirmPasskey(connInfo, true);
  }
  void onAuthenticationComplete(NimBLEConnInfo &connInfo) override {
    Serial.print("BLE: authentication complete, encrypted=");
    Serial.println(connInfo.isEncrypted() ? "yes" : "no");
    // Do not forcibly disconnect an unencrypted HID device here.
    // A number of BLE keyboards establish their HID link first and
    // negotiate encryption/pairing asynchronously afterwards.
  }
};
KeyboardClientCallbacks keyboardClientCallbacks;

void finishBLEScan();

class BLEScanCallbacks : public NimBLEScanCallbacks {
  void onResult(const NimBLEAdvertisedDevice *device) override {
    NimBLEAddress addr = device->getAddress();
    String name = device->haveName() ? String(device->getName().c_str()) : String();
    String lowerName = name;
    lowerName.toLowerCase();

    // Only show devices that look like BLE HID keyboards. This keeps phones,
    // earbuds, watches, sensors, etc. out of the keyboard selection list.
    bool hid = device->isAdvertisingService(NimBLEUUID((uint16_t)0x1812));
    bool keyboardName = lowerName.indexOf("keyboard") >= 0 ||
                        lowerName.indexOf("kbd") >= 0 ||
                        lowerName.indexOf("keypad") >= 0 ||
                        lowerName.indexOf("typing") >= 0 ||
                        lowerName.indexOf("keys") >= 0;
    bool keyboardAppearance = (device->getAppearance() == 0x03C1);

    if (!(hid || keyboardName || keyboardAppearance)) return;

    // Update an existing device when a later scan response provides its name.
    for (int i = 0; i < bleDeviceCount; ++i) {
      if (bleDevices[i].address == addr) {
        bleDevices[i].keyboardCandidate = true;
        if (name.length()) bleDevices[i].name = name;
        if (screen == BT_MENU) drawBTMenu();
        return;
      }
    }

    if (bleDeviceCount >= BLE_MAX) return;

    bleDevices[bleDeviceCount].address = addr;
    bleDevices[bleDeviceCount].name = name.length() ? name : String("Unbekannte Tastatur");
    bleDevices[bleDeviceCount].keyboardCandidate = true;
    ++bleDeviceCount;

    Serial.print("BLE keyboard found: ");
    Serial.print(bleDevices[bleDeviceCount - 1].name);
    Serial.print("  ");
    Serial.println(addr.toString().c_str());

    if (screen == BT_MENU) drawBTMenu();
  }

  void onScanEnd(const NimBLEScanResults &results, int reason) override {
    (void)results;
    Serial.print("BLE scan ended, reason=");
    Serial.println(reason);
    finishBLEScan();
  }
};
BLEScanCallbacks bleScanCallbacks;

#define BLE_KEY_QUEUE_SIZE 32
volatile char bleKeyQueue[BLE_KEY_QUEUE_SIZE];
volatile uint8_t bleKeyWrite = 0;
volatile uint8_t bleKeyRead = 0;
portMUX_TYPE bleQueueMux = portMUX_INITIALIZER_UNLOCKED;
uint8_t previousHidKeys[6] = {0, 0, 0, 0, 0, 0};
uint8_t previousHidModifiers = 0;

void bleQueuePush(char c) {
  portENTER_CRITICAL(&bleQueueMux);
  uint8_t next = (uint8_t)((bleKeyWrite + 1) % BLE_KEY_QUEUE_SIZE);
  if (next != bleKeyRead) {
    bleKeyQueue[bleKeyWrite] = c;
    bleKeyWrite = next;
  }
  portEXIT_CRITICAL(&bleQueueMux);
}

bool bleQueuePop(char &c) {
  bool ok = false;
  portENTER_CRITICAL(&bleQueueMux);
  if (bleKeyRead != bleKeyWrite) {
    c = bleKeyQueue[bleKeyRead];
    bleKeyRead = (uint8_t)((bleKeyRead + 1) % BLE_KEY_QUEUE_SIZE);
    ok = true;
  }
  portEXIT_CRITICAL(&bleQueueMux);
  return ok;
}

char hidToAscii(uint8_t key, bool shift) {
  if (key >= 0x04 && key <= 0x1D) {
    char c = (char)('a' + key - 0x04);
    return shift ? (char)(c - 32) : c;
  }
  if (key >= 0x1E && key <= 0x27) {
    static const char normal[] = "1234567890";
    static const char shifted[] = "!@#$%^&*()";
    return shift ? shifted[key - 0x1E] : normal[key - 0x1E];
  }
  switch (key) {
    case 0x2C: return ' ';
    case 0x2D: return shift ? '_' : '-';
    case 0x2E: return shift ? '+' : '=';
    case 0x2F: return shift ? '{' : '[';
    case 0x30: return shift ? '}' : ']';
    case 0x31: return shift ? '|' : '\\';
    case 0x33: return shift ? ':' : ';';
    case 0x34: return shift ? '"' : '\'';
    case 0x35: return shift ? '~' : '`';
    case 0x36: return shift ? '<' : ',';
    case 0x37: return shift ? '>' : '.';
    case 0x38: return shift ? '?' : '/';
    default: return 0;
  }
}

void keyboardNotify(NimBLERemoteCharacteristic *characteristic, uint8_t *data, size_t length, bool isNotify) {
  static bool firstReportLogged = false;
  (void)characteristic;
  (void)isNotify;

  if (!data || length < 8) return;

  if (!firstReportLogged) {
    firstReportLogged = true;
    Serial.print("BLE HID first report length=");
    Serial.println((int)length);
  }

  // Standard BLE HID boot keyboard report:
  // [modifier][reserved][key1..key6] = 8 bytes.
  // Generic HID reports may prepend a Report ID byte.
  size_t off = 0;
  if (length >= 9) {
    // Prefer a Report-ID-prefixed layout when it produces a valid 8-byte keyboard report.
    off = 1;
  }

  if (length < off + 8) off = 0;
  if (length < off + 8) return;

  uint8_t modifiers = data[off + 0];
  bool shift = (modifiers & 0x02) || (modifiers & 0x20);

  uint8_t currentKeys[6];
  memcpy(currentKeys, data + off + 2, 6);

  // Generate only newly pressed keys.
  for (int slot = 0; slot < 6; ++slot) {
    uint8_t key = currentKeys[slot];
    if (!key) continue;

    bool wasDown = false;
    for (int oldSlot = 0; oldSlot < 6; ++oldSlot) {
      if (previousHidKeys[oldSlot] == key) {
        wasDown = true;
        break;
      }
    }
    if (wasDown) continue;

    if (key == 0x2A) { bleQueuePush('\b'); continue; } // Backspace
    if (key == 0x28) { bleQueuePush('\r'); continue; } // Enter
    if (key == 0x2B) { bleQueuePush('\t'); continue; } // Tab
    if (key == 0x29) continue;                         // Escape
    if (key == 0x2C && (modifiers & 0x11)) { bleQueuePush('\n'); continue; } // Ctrl+Space

    char c = hidToAscii(key, shift);
    if (c) bleQueuePush(c);
  }

  memcpy(previousHidKeys, currentKeys, sizeof(previousHidKeys));
  previousHidModifiers = modifiers;
}


void startBLEScan() {
  if (bleScanBusy || bleKeyboardConnected) return;

  memset(previousHidKeys, 0, sizeof(previousHidKeys));
  previousHidModifiers = 0;
  bleScanBusy = true;
  bleScanStartedFromMenu = (screen == BT_MENU);
  bleDeviceCount = 0;
  menuIndex = 0;

  NimBLEScan *scan = NimBLEDevice::getScan();
  scan->stop();
  scan->setScanCallbacks(&bleScanCallbacks, false);

  // Passive + asynchronous scanning keeps the ESP32-C6 responsive and avoids
  // blocking the UI for several seconds. HID service UUID is normally in the
  // advertisement, so the keyboard can still be identified without a scan response.
  scan->setActiveScan(true);
  scan->setInterval(80);
  scan->setWindow(60);
  scan->setMaxResults(0);
  scan->clearResults();
  scan->start(5000, false, true);
}

void finishBLEScan() {
  bleScanBusy = false;
  if (screen == BT_MENU) drawBTMenu();
}



void disconnectBLEKeyboard() {
  if (bleClient) {
    if (bleClient->isConnected()) bleClient->disconnect();
    NimBLEDevice::deleteClient(bleClient);
    bleClient = nullptr;
  }
  bleKeyboardConnected = false;
  bleKeyboardReady = false;
  bleInputChar = nullptr;
  memset(previousHidKeys, 0, sizeof(previousHidKeys));
  previousHidModifiers = 0;
}

bool subscribeBLECharacteristic(NimBLERemoteCharacteristic *ch) {
  if (!ch) return false;

  if (ch->canNotify()) {
    if (ch->subscribe(true, keyboardNotify)) {
      bleInputChar = ch;
      return true;
    }
  }
  if (ch->canIndicate()) {
    if (ch->subscribe(false, keyboardNotify)) {
      bleInputChar = ch;
      return true;
    }
  }
  return false;
}


bool connectBLEKeyboard(int index) {
  bleLastError = "";

  if (index < 0 || index >= bleDeviceCount) {
    bleLastError = "invalid device";
    return false;
  }

  NimBLEDevice::getScan()->stop();
  bleScanBusy = false;
  disconnectBLEKeyboard();
  bleKeyboardReady = false;
  memset(previousHidKeys, 0, sizeof(previousHidKeys));
  previousHidModifiers = 0;

  Serial.println();
  Serial.println("========== BLE KEYBOARD CONNECT ==========");
  Serial.print("Name: ");
  Serial.println(bleDevices[index].name);
  Serial.print("Address: ");
  Serial.println(bleDevices[index].address.toString().c_str());

  bleClient = NimBLEDevice::createClient();
  if (!bleClient) {
    bleLastError = "createClient failed";
    Serial.println("BLE ERROR: createClient failed");
    return false;
  }

  bleClient->setClientCallbacks(&keyboardClientCallbacks, false);
  bleClient->setConnectTimeout(10000);
  bleClient->setConnectionParams(12, 24, 0, 200);

  Serial.println("BLE: connecting...");
  if (!bleClient->connect(bleDevices[index].address)) {
    bleLastError = "connect() failed";
    Serial.println("BLE ERROR: connect() failed");
    disconnectBLEKeyboard();
    return false;
  }

  Serial.println("BLE: connected");

  // Start security, but do not require encryption before discovering HID.
  // Many BLE keyboards expose HID immediately and negotiate security afterwards.
  bleClient->secureConnection();
  delay(150);

  NimBLERemoteService *hidService = bleClient->getService(NimBLEUUID((uint16_t)0x1812));
  if (!hidService) {
    bleLastError = "HID service 0x1812 missing";
    Serial.println("BLE ERROR: HID service 0x1812 not found");
    disconnectBLEKeyboard();
    return false;
  }
  Serial.println("BLE: HID service 0x1812 found");

  // First try the standard Boot Keyboard Input report.
  NimBLERemoteCharacteristic *bootInput =
      hidService->getCharacteristic(NimBLEUUID((uint16_t)0x2A22));

  if (bootInput) {
    Serial.print("BLE: boot input 0x2A22 notify=");
    Serial.print(bootInput->canNotify() ? "yes" : "no");
    Serial.print(" indicate=");
    Serial.println(bootInput->canIndicate() ? "yes" : "no");

    if (subscribeBLECharacteristic(bootInput)) {
      bleKeyboardConnected = true;
      bleKeyboardReady = true;
      bleLastError = "";
      Serial.println("BLE SUCCESS: subscribed to 0x2A22");
      return true;
    }
  }

  // Generic HID report characteristic.
  NimBLERemoteCharacteristic *report =
      hidService->getCharacteristic(NimBLEUUID((uint16_t)0x2A4D));

  if (report) {
    Serial.print("BLE: generic input 0x2A4D notify=");
    Serial.print(report->canNotify() ? "yes" : "no");
    Serial.print(" indicate=");
    Serial.println(report->canIndicate() ? "yes" : "no");

    if (subscribeBLECharacteristic(report)) {
      bleKeyboardConnected = true;
      bleKeyboardReady = true;
      bleLastError = "";
      Serial.println("BLE SUCCESS: subscribed to 0x2A4D");
      return true;
    }
  }

  // Last resort: inspect every HID characteristic and use the first
  // notifiable/indicatable characteristic.
  const auto &chars = hidService->getCharacteristics();
  for (NimBLERemoteCharacteristic *ch : chars) {
    if (!ch) continue;

    String uuid = String(ch->getUUID().toString().c_str());
    Serial.print("BLE HID characteristic ");
    Serial.print(uuid);
    Serial.print(" notify=");
    Serial.print(ch->canNotify() ? "yes" : "no");
    Serial.print(" indicate=");
    Serial.println(ch->canIndicate() ? "yes" : "no");

    if (subscribeBLECharacteristic(ch)) {
      bleKeyboardConnected = true;
      bleKeyboardReady = true;
      Serial.print("BLE SUCCESS: fallback subscribed to ");
      Serial.println(uuid);
      return true;
    }
  }

  bleLastError = "no usable HID input report";
  Serial.println("BLE ERROR: no usable HID input report");
  disconnectBLEKeyboard();
  return false;
}


void drawBTMenu() {
  clearScreen();
  title("Bluetooth");
  tft.setTextSize(1);
  tft.setTextColor(bleKeyboardConnected ? C_GREEN : C_GREY);
  tft.setCursor(8, 44);
  tft.print(bleKeyboardConnected ? "Keyboard connected" : "No keyboard connected");

  if (bleDeviceCount == 0) {
    tft.setTextColor(C_GREY);
    tft.setCursor(8, 70);
    tft.print("Scanning for BLE devices...");
    footer("OK=Scan   BT1=Back");
    return;
  }

  int y = 62;
  for (int i = 0; i < bleDeviceCount && y < 220; ++i) {
    bool selected = (i == menuIndex);
    tft.fillRoundRect(5, y - 3, 230, 30, 4, selected ? C_BLUE : C_BLACK);
    tft.setTextColor(selected ? C_WHITE : C_GREEN);
    tft.setCursor(10, y + 1);
    String n = bleDevices[i].name;
    if (n.length() > 27) n = n.substring(0, 27);
    tft.print(n);
    y += 32;
  }
  footer("UP/DOWN  OK=Connect  BT1=Back");
}


// ========================= FILESYSTEM / PACKAGES =========================
const char *PKG_DIR = "/packages";
const char *PKG_INDEX = "/packages/index.txt";
String pkgRepo = "";

// MiniBrew uses a tiny line based index:
// name|version|url|description
// url may be "builtin:" for packages implemented by MiniOS itself.
const char *DEFAULT_PKG_INDEX =
  "# MiniBrew built-in package catalog\n"
  "coreutils|1.0|builtin:coreutils|Core shell utilities and filesystem helpers\n"
  "nettools|1.0|builtin:nettools|WiFi, ping and network diagnostics\n"
  "sysutils|1.0|builtin:sysutils|System, board, memory, flash and reset tools\n"
  "textutils|1.0|builtin:textutils|Text, file inspection and hashing tools\n"
  "devtools|1.0|builtin:devtools|Developer-oriented terminal utilities\n"
  "games|1.0|builtin:games|Pong, Snake, Tetris, Breakout and Invaders\n"
  "nano|1.0|builtin:nano|MiniOS terminal editor package placeholder\n"
  "wget|1.0|builtin:wget|HTTP download helper package placeholder\n"
  "curl|1.0|builtin:curl|HTTP client helper package placeholder\n"
  "neofetch|1.0|builtin:neofetch|Compact MiniOS system information package\n"
  "fortune|1.0|builtin:fortune|Random MiniOS fortune package\n"
  "clock|1.0|builtin:clock|Date, time and uptime utilities\n"
  "storage|1.0|builtin:storage|LittleFS storage inspection utilities\n"
  "bluetooth|1.0|builtin:bluetooth|BLE keyboard scan/connect package\n"
  "wifi|1.0|builtin:wifi|WiFi scan/status/connect tools\n";

String normalizePath(String p) {
  p.trim();
  if (!p.startsWith("/")) p = "/" + p;
  while (p.indexOf("//") >= 0) p.replace("//", "/");
  return p;
}

String sanitizePackageName(String s) {
  s.trim();
  String out;
  for (size_t i = 0; i < s.length(); ++i) {
    char c = s[i];
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
        (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.') out += c;
  }
  return out;
}

bool writeDefaultPackageIndex() {
  if (!LittleFS.exists(PKG_DIR)) LittleFS.mkdir(PKG_DIR);
  File f = LittleFS.open(PKG_INDEX, "w");
  if (!f) return false;
  f.print(DEFAULT_PKG_INDEX);
  f.close();
  return true;
}

void loadPackageConfig() {
  pkgRepo = "";
  if (!LittleFS.exists("/packages/repo.cfg")) return;
  File f = LittleFS.open("/packages/repo.cfg", "r");
  if (f) {
    pkgRepo = f.readString();
    pkgRepo.trim();
    f.close();
  }
}

void savePackageConfig() {
  if (!LittleFS.exists(PKG_DIR)) LittleFS.mkdir(PKG_DIR);
  File f = LittleFS.open("/packages/repo.cfg", "w");
  if (f) {
    f.print(pkgRepo);
    f.close();
  }
}

void ensurePackageIndex() {
  if (!LittleFS.exists(PKG_INDEX)) writeDefaultPackageIndex();
}

bool fsDownloadText(const String &url, const String &path) {
  HTTPClient http;
  http.setTimeout(15000);
  if (!http.begin(url)) return false;
  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    http.end();
    return false;
  }
  File out = LittleFS.open(path, "w");
  if (!out) {
    http.end();
    return false;
  }
  NetworkClient *stream = http.getStreamPtr();
  int remaining = http.getSize();
  uint8_t buf[128];
  while (http.connected() && (remaining > 0 || remaining == -1)) {
    size_t avail = stream->available();
    if (avail) {
      size_t want = avail > sizeof(buf) ? sizeof(buf) : avail;
      int n = stream->readBytes(buf, want);
      if (n <= 0) break;
      out.write(buf, (size_t)n);
      if (remaining > 0) remaining -= n;
    }
    delay(1);
  }
  out.close();
  http.end();
  return true;
}

bool fsDownloadBinary(const String &url, const String &path) {
  return fsDownloadText(url, path);
}

String repoBaseFromIndex() {
  String base = pkgRepo;
  int p = base.lastIndexOf('/');
  if (p >= 0) base = base.substring(0, p + 1);
  return base;
}

bool findPackage(const String &name, String &version, String &url, String &description) {
  ensurePackageIndex();
  if (!LittleFS.exists(PKG_INDEX)) return false;
  File f = LittleFS.open(PKG_INDEX, "r");
  if (!f) return false;
  while (f.available()) {
    String line = f.readStringUntil('\n');
    line.trim();
    if (!line.length() || line.startsWith("#")) continue;
    int p1 = line.indexOf('|');
    if (p1 < 0) continue;
    int p2 = line.indexOf('|', p1 + 1);
    int p3 = line.indexOf('|', p2 + 1);
    if (p2 < 0 || p3 < 0) continue;
    String n = line.substring(0, p1); n.trim();
    if (!n.equalsIgnoreCase(name)) continue;
    version = line.substring(p1 + 1, p2); version.trim();
    url = line.substring(p2 + 1, p3); url.trim();
    description = line.substring(p3 + 1); description.trim();
    f.close();
    return true;
  }
  f.close();
  return false;
}

String pkgLogicalName(const String &name) {
  String safe = sanitizePackageName(name);
  String lower = safe;
  lower.toLowerCase();
  if (lower.endsWith(".txt") || lower.endsWith(".pkg") || lower.endsWith(".html") || lower.endsWith(".htm")) {
    int dot = safe.lastIndexOf('.');
    if (dot > 0) safe = safe.substring(0, dot);
  }
  return safe;
}

String pkgFilePath(const String &name) {
  return String(PKG_DIR) + "/" + pkgLogicalName(name) + ".pkg";
}

bool packageInstalled(const String &name) {
  String safe = pkgLogicalName(name);
  if (!safe.length()) return false;
  if (LittleFS.exists(pkgFilePath(safe))) return true;
  // Compatibility with older versions that stored the extension in the package name.
  String legacy = String(PKG_DIR) + "/" + sanitizePackageName(name) + ".pkg";
  return LittleFS.exists(legacy);
}

void writeBuiltinPackage(const String &name, const String &version, const String &description) {
  String safe = sanitizePackageName(name);
  String path = pkgFilePath(safe);
  File f = LittleFS.open(path, "w");
  if (!f) return;
  f.println("MINIBREW-PACKAGE=1");
  f.println("name=" + safe);
  f.println("version=" + version);
  f.println("type=builtin");
  f.close();

  File info = LittleFS.open(String(PKG_DIR) + "/" + safe + ".info", "w");
  if (info) {
    info.println("name=" + safe);
    info.println("version=" + version);
    info.println("type=builtin");
    info.close();
  }
}

void cmdPkgUpdate() {
  ensurePackageIndex();
  if (pkgRepo.length() == 0) {
    terminalPrint("pkg: local catalog ready");
    return;
  }
  if (pkgRepo.startsWith("builtin:")) {
    terminalPrint("pkg: built-in repository");
    ensurePackageIndex();
    websiteLoad();
    return;
  }
  if (WiFi.status() != WL_CONNECTED) {
    terminalPrint("pkg: WiFi not connected; local catalog kept");
    return;
  }
  terminalPrint("pkg: downloading index...");
  if (fsDownloadText(pkgRepo, PKG_INDEX)) terminalPrint("pkg: index updated");
  else terminalPrint("pkg: download failed; local catalog kept");
}

void cmdPkgList() {
  ensurePackageIndex();
  File root = LittleFS.open(PKG_DIR, "r");
  if (!root || !root.isDirectory()) {
    terminalPrint("No packages installed");
    if (root) root.close();
    return;
  }
  bool any = false;
  File file = root.openNextFile();
  while (file) {
    String name = file.name();
    if (name.endsWith(".pkg")) {
      any = true;
      terminalPrint(name.substring(strlen(PKG_DIR) + 1));
    }
    file.close();
    file = root.openNextFile();
  }
  root.close();
  if (!any) terminalPrint("No packages installed");
}

void cmdPkgSearch(const String &term) {
  ensurePackageIndex();
  File f = LittleFS.open(PKG_INDEX, "r");
  if (!f) { terminalPrint("pkg: index open failed"); return; }
  String q = term;
  q.toLowerCase();
  int hits = 0;
  while (f.available()) {
    String line = f.readStringUntil('\n');
    line.trim();
    if (!line.length() || line.startsWith("#")) continue;
    String test = line;
    test.toLowerCase();
    if (!q.length() || test.indexOf(q) >= 0) {
      int p1 = line.indexOf('|');
      int p2 = line.indexOf('|', p1 + 1);
      int p3 = line.indexOf('|', p2 + 1);
      if (p1 >= 0 && p2 > p1 && p3 > p2) {
        String n = line.substring(0, p1);
        String v = line.substring(p1 + 1, p2);
        String d = line.substring(p3 + 1);
        terminalPrint(n + " " + v + " - " + d);
      } else terminalPrint(line);
      if (++hits >= 12) break;
    }
  }
  f.close();
  if (!hits) terminalPrint("No packages found");
}

String normalizeGitHubRepo(String repo) {
  repo.trim();
  repo.replace("https://github.com/", "");
  repo.replace("http://github.com/", "");
  repo.replace("https://www.github.com/", "");
  repo.replace("http://www.github.com/", "");
  int q = repo.indexOf('?');
  if (q >= 0) repo = repo.substring(0, q);
  int h = repo.indexOf('#');
  if (h >= 0) repo = repo.substring(0, h);
  while (repo.endsWith("/")) repo.remove(repo.length() - 1);
  int blob = repo.indexOf("/blob/");
  if (blob >= 0) repo = repo.substring(0, blob);
  int tree = repo.indexOf("/tree/");
  if (tree >= 0) repo = repo.substring(0, tree);
  return repo;
}

bool isGitHubRepoName(const String &repo) {
  int slash = repo.indexOf('/');
  return slash > 0 && slash < repo.length() - 1 && repo.indexOf('/', slash + 1) < 0;
}

bool githubApiGet(const String &url, String &body) {
  if (WiFi.status() != WL_CONNECTED) return false;
  HTTPClient http;
  http.setTimeout(15000);
  http.setFollowRedirects(HTTPC_STRICT_FOLLOW_REDIRECTS);
  if (!http.begin(url)) return false;
  http.addHeader("User-Agent", "MiniOS-ESP32-C6");
  http.addHeader("Accept", "application/vnd.github+json");
  http.addHeader("X-GitHub-Api-Version", "2022-11-28");
  int code = http.GET();
  if (code != HTTP_CODE_OK) {
    http.end();
    return false;
  }
  body = http.getString();
  http.end();
  return body.length() > 0;
}

String jsonStringValue(const String &json, const String &key, int from = 0) {
  String token = "\"" + key + "\"";
  int p = json.indexOf(token, from);
  if (p < 0) return "";
  p = json.indexOf(':', p + token.length());
  if (p < 0) return "";
  p++;
  while (p < (int)json.length() && (json[p] == ' ' || json[p] == '\t')) p++;
  if (p >= (int)json.length() || json[p] != '\"') return "";
  p++;
  String out;
  bool esc = false;
  while (p < (int)json.length()) {
    char c = json[p++];
    if (esc) {
      if (c == 'n') out += '\n';
      else if (c == 'r') out += '\r';
      else if (c == 't') out += '\t';
      else out += c;
      esc = false;
    } else if (c == '\\') {
      esc = true;
    } else if (c == '\"') {
      break;
    } else {
      out += c;
    }
  }
  return out;
}

String githubDefaultBranch(const String &repo) {
  String body;
  String url = "https://api.github.com/repos/" + repo;
  if (!githubApiGet(url, body)) return "main";
  String branch = jsonStringValue(body, "default_branch");
  return branch.length() ? branch : "main";
}

bool githubGetTree(const String &repo, const String &branch, String &treeJson) {
  String body;
  String url = "https://api.github.com/repos/" + repo + "/git/trees/" + branch + "?recursive=1";
  if (!githubApiGet(url, body)) return false;
  if (body.indexOf("\"tree\"") < 0) return false;
  treeJson = body;
  return true;
}

void githubInstallPath(const String &repo, const String &branch, const String &path) {
  String name = path;
  int slash = name.lastIndexOf('/');
  if (slash >= 0) name = name.substring(slash + 1);
  String safe = pkgLogicalName(name);
  if (!safe.length()) {
    terminalPrint("pkg: skipped invalid file: " + path);
    return;
  }
  String rawPath = path;
  rawPath.replace(" ", "%20");
  String url = "https://raw.githubusercontent.com/" + repo + "/" + branch + "/" + rawPath;
  String lowerPath = path; lowerPath.toLowerCase();
  bool isWebsiteAsset = lowerPath.endsWith(".png") || lowerPath.endsWith(".jpg") || lowerPath.endsWith(".jpeg") ||
                        lowerPath.endsWith(".gif") || lowerPath.endsWith(".webp") || lowerPath.endsWith(".ico") ||
                        lowerPath.endsWith(".css") || lowerPath.endsWith(".js");
  bool textFile = lowerPath.endsWith(".txt") || lowerPath.endsWith(".html") || lowerPath.endsWith(".htm") ||
                  lowerPath.endsWith(".json") || lowerPath.endsWith(".svg") || lowerPath.endsWith(".md");
  terminalPrint("pkg: downloading " + path);

  if (isWebsiteAsset) {
    if (!LittleFS.exists("/website")) LittleFS.mkdir("/website");
    if (!LittleFS.exists("/website/assets")) LittleFS.mkdir("/website/assets");
    String dst="/website/assets/"+safe;
    bool ok = fsDownloadBinary(url, dst);
    if (!ok) { LittleFS.remove(dst); terminalPrint("pkg: failed " + path); return; }
    terminalPrint("pkg: web asset installed " + dst);
    terminalPrint("web URL: /assets/" + safe);
    return;
  }

  String pkgPath = pkgFilePath(safe);
  bool ok = textFile ? fsDownloadText(url, pkgPath) : fsDownloadBinary(url, pkgPath);
  if (!ok) {
    LittleFS.remove(pkgPath);
    terminalPrint("pkg: failed " + path);
    return;
  }

  File info = LittleFS.open(String(PKG_DIR) + "/" + safe + ".info", "w");
  if (info) {
    info.println("name=" + safe);
    info.println("version=github");
    info.println(String("type=github-") + (textFile ? "text" : "asset"));
    info.println("repo=" + repo);
    info.println("path=" + path);
    info.println("url=" + url);
    info.close();
  }
  terminalPrint("pkg: installed " + safe);
}
void cmdPkgGitHub(const String &spec) {
  if (WiFi.status() != WL_CONNECTED) {
    terminalPrint("pkg: WiFi not connected");
    return;
  }

  String value = spec;
  value.trim();
  int split = value.indexOf(' ');
  String repo = split < 0 ? value : value.substring(0, split);
  String wantedFile = split < 0 ? "" : value.substring(split + 1);
  repo = normalizeGitHubRepo(repo);
  wantedFile.trim();

  if (!isGitHubRepoName(repo)) {
    terminalPrint("pkg: use owner/repository [file.txt]");
    return;
  }

  String branch = githubDefaultBranch(repo);
  terminalPrint("pkg: GitHub " + repo + " (" + branch + ")");

  String tree;
  if (!githubGetTree(repo, branch, tree)) {
    terminalPrint("pkg: GitHub repository/tree not found");
    return;
  }

  // GitHub's REST API returns pretty-printed JSON with spaces, e.g.
  // "type": "blob". Do not search for the compact literal "type":"blob".
  // Parse each object in the tree array independently so path/type always
  // come from the same file entry.
  int arrayStart = tree.indexOf('[', tree.indexOf("\"tree\""));
  int arrayEnd = (arrayStart >= 0) ? tree.indexOf(']', arrayStart + 1) : -1;
  if (arrayStart < 0 || arrayEnd < 0) {
    terminalPrint("pkg: invalid GitHub tree response");
    return;
  }

  int pos = arrayStart + 1;
  int found = 0;
  String wantedLower = wantedFile;
  wantedLower.toLowerCase();

  while (pos < arrayEnd) {
    int objStart = tree.indexOf('{', pos);
    if (objStart < 0 || objStart >= arrayEnd) break;
    int objEnd = tree.indexOf('}', objStart + 1);
    if (objEnd < 0 || objEnd >= arrayEnd) break;

    String entry = tree.substring(objStart, objEnd + 1);
    String entryType = jsonStringValue(entry, "type");
    String path = jsonStringValue(entry, "path");

    if (entryType == "blob" && path.length()) {
      String lowerPath = path;
      lowerPath.toLowerCase();
      bool textFile = lowerPath.endsWith(".txt");
      bool match = false;
      if (wantedFile.length()) {
        match = lowerPath == wantedLower;
        if (!match) {
          int slash = lowerPath.lastIndexOf('/');
          String base = slash >= 0 ? lowerPath.substring(slash + 1) : lowerPath;
          match = base == wantedLower;
        }
      } else {
        match = textFile;
      }

      if (match) {
        githubInstallPath(repo, branch, path);
        ++found;
        if (wantedFile.length()) break;
      }
    }

    pos = objEnd + 1;
    if (found >= 25) {
      terminalPrint("pkg: maximum 25 GitHub packages per install");
      break;
    }
  }

  if (!found) {
    if (wantedFile.length()) terminalPrint("pkg: file not found: " + wantedFile);
    else terminalPrint("pkg: no .txt packages found in repository");
  } else {
    terminalPrint("pkg: installed " + String(found) + " GitHub package(s)");
  }
}

void cmdPkgInstall(const String &name) {
  ensurePackageIndex();
  String wanted = name;
  wanted.trim();

  // GitHub shortcut:
  //   pkg install owner/repo
  //   pkg install owner/repo package.txt
  // With only owner/repo, every .txt file in the repository is installed.
  if (wanted.indexOf('/') >= 0 &&
      (wanted.startsWith("http://github.com/") ||
       wanted.startsWith("https://github.com/") ||
       wanted.indexOf(" ") >= 0 ||
       isGitHubRepoName(normalizeGitHubRepo(wanted)))) {
    if (wanted.startsWith("http://github.com/") || wanted.startsWith("https://github.com/")) {
      int sp = wanted.indexOf(' ');
      if (sp < 0) cmdPkgGitHub(wanted);
      else cmdPkgGitHub(wanted);
      return;
    }
    String first = wanted;
    int sp = wanted.indexOf(' ');
    if (sp >= 0) first = wanted.substring(0, sp);
    if (isGitHubRepoName(normalizeGitHubRepo(first))) {
      cmdPkgGitHub(wanted);
      return;
    }
  }

  String version, url, desc;
  if (!findPackage(wanted, version, url, desc)) {
    terminalPrint("pkg: package not found: " + wanted);
    terminalPrint("pkg search " + wanted);
    return;
  }
  String safe = pkgLogicalName(wanted);
  if (!safe.length()) { terminalPrint("pkg: invalid package name"); return; }

  if (url.startsWith("builtin:")) {
    writeBuiltinPackage(safe, version, desc);
    terminalPrint("pkg: installed " + safe + " " + version + " [builtin]");
    return;
  }

  if (WiFi.status() != WL_CONNECTED) {
    terminalPrint("pkg: WiFi not connected");
    return;
  }
  if (!url.startsWith("http://") && !url.startsWith("https://")) {
    String base = repoBaseFromIndex();
    if (!base.length()) { terminalPrint("pkg: invalid URL"); return; }
    url = base + url;
  }
  String path = pkgFilePath(safe);
  terminalPrint("pkg: installing " + safe);
  if (!fsDownloadBinary(url, path)) {
    LittleFS.remove(path);
    terminalPrint("pkg: install failed");
    return;
  }
  File info = LittleFS.open(String(PKG_DIR) + "/" + safe + ".info", "w");
  if (info) {
    info.println("name=" + safe);
    info.println("version=" + version);
    info.println("type=remote");
    info.println("url=" + url);
    info.println("description=" + desc);
    info.close();
  }
  terminalPrint("pkg: installed " + safe + " " + version);
}

void cmdPkgRemove(const String &name) {
  String safe = pkgLogicalName(name);
  if (!safe.length()) { terminalPrint("pkg: invalid package name"); return; }
  String path = pkgFilePath(safe);
  String info = String(PKG_DIR) + "/" + safe + ".info";
  String legacy = String(PKG_DIR) + "/" + sanitizePackageName(name) + ".pkg";
  bool removed = false;
  if (LittleFS.exists(path)) { LittleFS.remove(path); removed = true; }
  if (LittleFS.exists(legacy)) { LittleFS.remove(legacy); removed = true; }
  if (LittleFS.exists(info)) LittleFS.remove(info);
  terminalPrint(removed ? "pkg: removed " + safe : "pkg: not installed");
}

void cmdPkgInfo(const String &name) {
  String safe = pkgLogicalName(name);
  String infoPath = String(PKG_DIR) + "/" + safe + ".info";
  if (LittleFS.exists(infoPath)) {
    File f = LittleFS.open(infoPath, "r");
    while (f && f.available()) terminalPrint(f.readStringUntil('\n'));
    if (f) f.close();
    return;
  }
  String version, url, desc;
  if (findPackage(safe, version, url, desc)) {
    terminalPrint("name=" + safe);
    terminalPrint("version=" + version);
    terminalPrint("available=yes");
    terminalPrint("source=" + url);
    terminalPrint("description=" + desc);
    return;
  }
  terminalPrint("pkg: package not found");
}

void cmdPkgRepo(const String &url) {
  String value = url;
  value.trim();
  if (!value.length()) {
    terminalPrint(pkgRepo.length() ? pkgRepo : "pkg: built-in/local catalog");
    return;
  }
  if (value == "default" || value == "builtin" || value == "local") {
    pkgRepo = "";
    savePackageConfig();
    writeDefaultPackageIndex();
    terminalPrint("pkg: local catalog selected");
    return;
  }
  pkgRepo = value;
  savePackageConfig();
  terminalPrint("pkg repo saved");
}

void cmdPkgDf() {
  size_t total = LittleFS.totalBytes();
  size_t used = LittleFS.usedBytes();
  terminalPrint("FS total: " + String((unsigned long)total));
  terminalPrint("FS used : " + String((unsigned long)used));
  terminalPrint("FS free : " + String((unsigned long)(total - used)));
}

void cmdPkgDoctor() {
  ensurePackageIndex();
  terminalPrint(LittleFS.exists(PKG_INDEX) ? "pkg doctor: index OK" : "pkg doctor: index ERROR");
  terminalPrint(LittleFS.exists(PKG_DIR) ? "pkg doctor: directory OK" : "pkg doctor: directory ERROR");
  terminalPrint("pkg repo: " + String(pkgRepo.length() ? pkgRepo : "local built-in catalog"));
}

void cmdPkgClean() {
  File root = LittleFS.open(PKG_DIR, "r");
  if (!root || !root.isDirectory()) {
    if (root) root.close();
    terminalPrint("pkg clean: nothing to clean");
    return;
  }
  int removed = 0;
  File file = root.openNextFile();
  while (file) {
    String name = file.name();
    file.close();
    File next = root.openNextFile();
    if (name.endsWith(".tmp")) { if (LittleFS.remove(name)) removed++; }
    file = next;
  }
  root.close();
  terminalPrint("pkg clean: removed " + String(removed) + " temp files");
}

void cmdPkgRun(const String &name) {
  String safe = pkgLogicalName(name);
  if (!safe.length()) { terminalPrint("pkg run: invalid package name"); return; }

  String path = pkgFilePath(safe);
  if (!LittleFS.exists(path)) {
    String legacy = String(PKG_DIR) + "/" + sanitizePackageName(name) + ".pkg";
    if (LittleFS.exists(legacy)) path = legacy;
    else {
      terminalPrint("pkg run: not installed: " + safe);
      terminalPrint("Try: pkg list");
      return;
    }
  }

  // Built-in helper packages
  if (safe == "neofetch" || safe == "sysutils") { cmdBoard(); cmdFree(); cmdFlash(); return; }
  if (safe == "nettools" || safe == "wifi") { terminalPrint("nettools: use wifi status / wifi scan / ping <host>"); return; }
  if (safe == "clock") { cmdClock(); return; }
  if (safe == "storage") { cmdPkgDf(); return; }
  if (safe == "games") { terminalPrint("games: pong snake tetris breakout invaders"); return; }
  if (safe == "textutils") { terminalPrint("textutils: cat head tail wc find hash"); return; }
  if (safe == "devtools") { terminalPrint("devtools: sysinfo board env uname stat hash"); return; }
  if (safe == "bluetooth") { terminalPrint("bluetooth: use bt scan / bt devices / bt connect <n>"); return; }
  if (safe == "coreutils") { terminalPrint("coreutils: ls cd pwd cp rm rename mkdir touch cat df"); return; }
  if (safe == "fortune") {
    const char *fortunes[] = {
      "MiniOS: small device, big ideas.",
      "Tip: use 'help' to explore MiniOS.",
      "Tip: try 'pkg search' to browse packages.",
      "ESP32-C6 + MiniOS = tiny terminal with WiFi."
    };
    terminalPrint(fortunes[random(0, 4)]);
    return;
  }

  // Text package = MiniOS shell script. Each non-empty, non-comment line is executed.
  File f = LittleFS.open(path, "r");
  if (!f) { terminalPrint("pkg run: cannot open " + safe); return; }
  terminalPrint("pkg run: " + safe);

  bool scriptHeaderSeen = false;
  bool firstContentLine = true;
  int lines = 0;

  while (f.available()) {
    String line = f.readStringUntil('\n');
    line.trim();

    if (!line.length()) continue;

    // Optional MiniOS script header.
    // A package can look like:
    // MINIOS_SCRIPT
    // echo Test
    // ...
    if (firstContentLine) {
      firstContentLine = false;
      String header = line;
      header.toUpperCase();
      if (header == "MINIOS_SCRIPT") {
        scriptHeaderSeen = true;
        terminalPrint("pkg run: MiniOS script");
        continue;
      }
    }

    // Comments are ignored.
    if (line.startsWith("#")) continue;

    terminalPrint("> " + line);
    executeCommand(line);

    if (++lines >= 100) {
      terminalPrint("pkg run: stopped after 100 commands");
      break;
    }
  }

  f.close();

  if (!lines) {
    if (scriptHeaderSeen) terminalPrint("pkg run: script contains no commands");
    else terminalPrint("pkg run: package contains no commands");
  }
}

void handlePkgCommand(String args) {
  args.trim();
  String lower = args;
  lower.toLowerCase();

  if (lower == "help" || lower.length() == 0) {
    terminalPrint("pkg update");
    terminalPrint("pkg search [term]");
    terminalPrint("pkg install <name> | owner/repo [file]");
    terminalPrint("GitHub file types: txt/html/css/js/png/jpg/etc. supported");
    terminalPrint("pkg remove/uninstall <name>");
    terminalPrint("pkg list / pkg info <name>");
    terminalPrint("pkg repo <url|local>");
    terminalPrint("pkg run <name> / doctor / clean / df");
    terminalPrint("Script packages may start with: MINIOS_SCRIPT");
    terminalPrint("pkg install owner/repo [file.txt]");
    terminalPrint("GitHub images/CSS/JS automatically go to /website/assets");
    return;
  }
  if (lower == "update") { cmdPkgUpdate(); return; }
  if (lower == "list" || lower == "installed") { cmdPkgList(); return; }
  if (lower == "df") { cmdPkgDf(); return; }
  if (lower == "doctor") { cmdPkgDoctor(); return; }
  if (lower == "clean") { cmdPkgClean(); return; }
  if (lower.startsWith("search")) {
    String q = "";
    if (args.length() > 6) q = args.substring(6);
    q.trim();
    cmdPkgSearch(q);
    return;
  }
  if (lower.startsWith("install ")) { cmdPkgInstall(args.substring(8)); return; }
  if (lower.startsWith("remove ")) { cmdPkgRemove(args.substring(7)); return; }
  if (lower.startsWith("uninstall ")) { cmdPkgRemove(args.substring(10)); return; }
  if (lower.startsWith("info ")) { cmdPkgInfo(args.substring(5)); return; }
  if (lower.startsWith("run ")) { cmdPkgRun(args.substring(4)); return; }
  if (lower.startsWith("repo ")) { cmdPkgRepo(args.substring(5)); return; }
  terminalPrint("MiniBrew/pkg: unknown subcommand");
  terminalPrint("Try: pkg help");
}

// ========================= FILESYSTEM SHELL =========================
String currentDir = "/";

String resolvePath(String p) {
  p.trim();
  if (!p.length()) return currentDir;
  if (p == ".") return currentDir;
  if (p == "..") {
    if (currentDir == "/") return "/";
    int slash = currentDir.lastIndexOf('/');
    if (slash <= 0) return "/";
    return currentDir.substring(0, slash);
  }
  if (p.startsWith("/")) return normalizePath(p);
  if (currentDir == "/") return normalizePath("/" + p);
  return normalizePath(currentDir + "/" + p);
}

bool findUniqueChildByPrefix(const String &inputPath, String &resolved) {
  String p = inputPath; p.trim();
  int slash = p.lastIndexOf('/');
  String parent = (slash >= 0) ? p.substring(0, slash) : ".";
  String prefix = (slash >= 0) ? p.substring(slash + 1) : p;
  parent = resolvePath(parent);
  if (prefix.length() == 0) return false;
  File dir = LittleFS.open(parent, "r");
  if (!dir || !dir.isDirectory()) { if (dir) dir.close(); return false; }
  String found = ""; int matches = 0;
  File f = dir.openNextFile();
  while (f) {
    String n = String(f.name());
    int last = n.lastIndexOf('/');
    if (last >= 0) n = n.substring(last + 1);
    if (n.startsWith(prefix)) { found = n; ++matches; }
    f.close();
    f = dir.openNextFile();
  }
  dir.close();
  if (matches == 1) {
    if (parent == "/") resolved = "/" + found;
    else resolved = parent + "/" + found;
    resolved = normalizePath(resolved);
    return true;
  }
  return false;
}

String resolvePathFlexible(String p) {
  p.trim();
  if (!p.length()) return currentDir;
  String exact = resolvePath(p);
  if (LittleFS.exists(exact)) return exact;
  String unique;
  if (findUniqueChildByPrefix(p, unique)) return unique;
  return exact;
}

void cmdPwd() { terminalPrint(currentDir); }

void cmdCd(String pathArg) {
  pathArg.trim();
  if (!pathArg.length() || pathArg == "~" || pathArg.equalsIgnoreCase("home")) { currentDir = "/"; terminalPrint(currentDir); return; }
  String path = resolvePathFlexible(pathArg);
  File d = LittleFS.open(path, "r");
  if (!d || !d.isDirectory()) {
    terminalPrint("cd: not a directory");
    if (d) d.close();
    return;
  }
  d.close();
  currentDir = path;
  terminalPrint(currentDir);
}

void cmdTree(String pathArg, int depth = 0) {
  String path = resolvePathFlexible(pathArg.length() ? pathArg : ".");
  File dir = LittleFS.open(path, "r");
  if (!dir || !dir.isDirectory()) {
    terminalPrint("tree: not a directory");
    if (dir) dir.close();
    return;
  }
  if (depth == 0) terminalPrint(path);
  File f = dir.openNextFile();
  int shown = 0;
  while (f && shown < 20) {
    String n = String(f.name());
    int slash = n.lastIndexOf('/');
    if (slash >= 0) n = n.substring(slash + 1);
    String line;
    for (int i = 0; i < depth; ++i) line += "  ";
    line += f.isDirectory() ? "+-- " : "`-- ";
    line += n;
    terminalPrint(line);
    String child = String(f.name());
    bool isDir = f.isDirectory();
    f.close();
    if (isDir && depth < 2) cmdTree(child, depth + 1);
    ++shown;
    f = dir.openNextFile();
  }
  dir.close();
}

bool copyFile(const String &src, const String &dst) {
  File in = LittleFS.open(src, "r");
  if (!in || in.isDirectory()) { if (in) in.close(); return false; }
  File out = LittleFS.open(dst, "w");
  if (!out) { in.close(); return false; }
  uint8_t buf[128];
  while (in.available()) {
    int n = in.read(buf, sizeof(buf));
    if (n <= 0) break;
    if (out.write(buf, n) != (size_t)n) { in.close(); out.close(); return false; }
  }
  in.close(); out.close();
  return true;
}

void cmdWrite(String args, bool appendMode) {
  int sp = args.indexOf(' ');
  if (sp < 0) { terminalPrint(appendMode ? "append <file> <text>" : "write <file> <text>"); return; }
  String path = resolvePath(args.substring(0, sp));
  String text = args.substring(sp + 1);
  File f = LittleFS.open(path, appendMode ? "a" : "w");
  if (!f) { terminalPrint("write: failed"); return; }
  f.println(text);
  f.close();
  terminalPrint((appendMode ? "appended " : "wrote ") + path);
}

void cmdRename(String args) {
  int sp = args.indexOf(' ');
  if (sp < 0) { terminalPrint("rename <old> <new>"); return; }
  String a = resolvePathFlexible(args.substring(0, sp));
  String b = resolvePathFlexible(args.substring(sp + 1));
  b.trim();
  if (LittleFS.rename(a, b)) terminalPrint("renamed");
  else terminalPrint("rename: failed");
}

void cmdCopy(String args) {
  int sp = args.indexOf(' ');
  if (sp < 0) { terminalPrint("cp <source> <destination>"); return; }
  String a = resolvePathFlexible(args.substring(0, sp));
  String b = resolvePathFlexible(args.substring(sp + 1));
  b.trim();
  terminalPrint(copyFile(a, b) ? "copied" : "cp: failed");
}

// ========================= FILE COMMANDS =========================
void cmdLs(const String &pathArg) {
  String path = resolvePathFlexible(pathArg.length() ? pathArg : ".");
  File dir = LittleFS.open(path, "r");
  if (!dir || !dir.isDirectory()) {
    terminalPrint("ls: not a directory");
    if (dir) dir.close();
    return;
  }
  File f = dir.openNextFile();
  while (f) {
    String line = f.isDirectory() ? "<DIR> " : "      ";
    line += f.name();
    if (!f.isDirectory()) { line += " ("; line += String((unsigned long)f.size()); line += ")"; }
    terminalPrint(line);
    f.close();
    f = dir.openNextFile();
  }
  dir.close();
}

void cmdCat(const String &pathArg) {
  String path = resolvePathFlexible(pathArg);
  File f = LittleFS.open(path, "r");
  if (!f) { terminalPrint("cat: file not found"); return; }
  int count = 0;
  while (f.available() && count < 8) {
    String line = f.readStringUntil('\n');
    line.trim();
    terminalPrint(line);
    ++count;
  }
  f.close();
}

void cmdMkdir(const String &pathArg) {
  String path = resolvePathFlexible(pathArg);
  if (LittleFS.mkdir(path)) terminalPrint("mkdir: " + path);
  else terminalPrint("mkdir: failed");
}

void cmdRmdir(const String &pathArg) {
  String path = resolvePathFlexible(pathArg);
  if (path == "/" || path == "/packages") { terminalPrint("rmdir: protected path"); return; }
  if (LittleFS.rmdir(path)) terminalPrint("rmdir: " + path);
  else terminalPrint("rmdir: failed");
}

void cmdTouch(const String &pathArg) {
  String path = resolvePathFlexible(pathArg);
  File f = LittleFS.open(path, "a");
  if (f) { f.close(); terminalPrint("created " + path); }
  else terminalPrint("touch: failed");
}

void cmdRm(const String &pathArg) {
  String path = resolvePathFlexible(pathArg);
  if (path == "/" || path == "/packages") { terminalPrint("rm: protected path"); return; }
  if (LittleFS.remove(path)) terminalPrint("removed " + path);
  else terminalPrint("rm: failed/not found");
}

// ========================= SYSTEM COMMANDS =========================
void printUptime() {
  unsigned long total = millis() / 1000UL;
  unsigned long h = total / 3600UL;
  unsigned long m = (total / 60UL) % 60UL;
  unsigned long s = total % 60UL;
  terminalPrint("uptime " + String(h) + "h " + String(m) + "m " + String(s) + "s");
}

void cmdSysInfo() {
  terminalPrint("chip: ESP32-C6");
  terminalPrint("cpu: " + String(getCpuFrequencyMhz()) + " MHz");
  terminalPrint("flash: " + String((unsigned long)(ESP.getFlashChipSize() / 1024UL / 1024UL)) + " MB");
  terminalPrint("heap: " + String((unsigned long)ESP.getFreeHeap()));
  terminalPrint("minheap: " + String((unsigned long)ESP.getMinFreeHeap()));
}

void cmdSound(String mode) {
  mode.trim(); mode.toLowerCase();
#if BUZZER_PIN >= 0
  if (mode == "on") { terminalPrint("sound: on"); }
  else if (mode == "off") { terminalPrint("sound: off"); }
  else if (mode == "beep") { tone(BUZZER_PIN, 1000, 80); terminalPrint("beep"); }
  else terminalPrint("sound on|off|beep");
#else
  if (mode == "status") terminalPrint("sound: no buzzer hardware");
  else if (mode == "on" || mode == "off" || mode == "beep") terminalPrint("sound: no buzzer pin configured");
  else terminalPrint("sound on|off|beep|status");
#endif
}

void cmdPing(String target) {
  target.trim();
  if (!target.length()) {
    terminalPrint("usage: ping <website>");
    return;
  }

  if (WiFi.status() != WL_CONNECTED) {
    terminalPrint("ping: WiFi not connected");
    return;
  }

  // Accept google.com, https://google.com, or http://google.com.
  String url = target;
  if (!url.startsWith("http://") && !url.startsWith("https://")) {
    url = "http://" + url;
  }

  terminalPrint("PING " + target + "...");

  HTTPClient http;
  http.setConnectTimeout(4000);
  http.setTimeout(5000);
  http.setFollowRedirects(HTTPC_FORCE_FOLLOW_REDIRECTS);

  unsigned long started = millis();
  if (!http.begin(url)) {
    terminalPrint("ping: invalid URL");
    return;
  }

  int code = http.GET();
  unsigned long elapsed = millis() - started;

  if (code > 0) {
    terminalPrint("reply: HTTP " + String(code) + "  " + String(elapsed) + " ms");
  } else {
    terminalPrint("request failed: " + http.errorToString(code));
  }

  http.end();
}


// ========================= EXTRA TERMINAL COMMANDS =========================
String trimArg(const String &s) {
  String x = s;
  x.trim();
  return x;
}

void cmdDateNow() {
  struct tm ti;
  if (getLocalTime(&ti, 50)) {
    char buf[32];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &ti);
    terminalPrint(String(buf));
  } else {
    terminalPrint("date: system time not synchronized");
  }
}

void cmdClock() {
  cmdDateNow();
  printUptime();
}

void cmdFree() {
  terminalPrint("heap free: " + String((unsigned long)ESP.getFreeHeap()));
  terminalPrint("heap min : " + String((unsigned long)ESP.getMinFreeHeap()));
  terminalPrint("heap size: " + String((unsigned long)ESP.getHeapSize()));
}

void cmdFlash() {
  terminalPrint("flash size : " + String((unsigned long)(ESP.getFlashChipSize() / 1024UL / 1024UL)) + " MB");
  terminalPrint("flash speed: " + String((unsigned long)(ESP.getFlashChipSpeed() / 1000000UL)) + " MHz");
}

void cmdResetInfo() {
  terminalPrint("reset reason: " + String((int)esp_reset_reason()));
}

void cmdBoard() {
  terminalPrint("board: ESP32-C6");
  terminalPrint("arduino core: ESP32 3.x");
  terminalPrint("display: ST7789V3 240x280");
  terminalPrint("wifi: 2.4 GHz");
  terminalPrint("bluetooth: BLE");
}

void cmdWhoAmI() {
  terminalPrint("user: minios");
  terminalPrint("host: minios-c6");
}

void cmdEnv() {
  terminalPrint("SHELL=minios");
  terminalPrint("HOSTNAME=MiniOS-C6");
  terminalPrint("DISPLAY=ST7789V3");
  terminalPrint("FS=LittleFS");
}

void cmdUname() {
  terminalPrint("MiniOS MiniOS-C6 ESP32-C6 3.x");
}

void cmdVersionLong() {
  terminalPrint(String("MiniOS ") + MINIOS_VERSION + " command shell");
  terminalPrint("terminal: green text, history, BLE HID");
  terminalPrint("filesystem: LittleFS");
  terminalPrint("package manager: MiniBrew");
}

void cmdLsLong(const String &pathArg) {
  String path = resolvePath(pathArg.length() ? pathArg : ".");
  File dir = LittleFS.open(path, "r");
  if (!dir || !dir.isDirectory()) {
    terminalPrint("ll: not a directory");
    if (dir) dir.close();
    return;
  }
  File f = dir.openNextFile();
  while (f) {
    String line = f.isDirectory() ? "d " : "- ";
    line += f.name();
    line += " ";
    line += String((unsigned long)f.size());
    terminalPrint(line);
    f.close();
    f = dir.openNextFile();
  }
  dir.close();
}

void cmdStat(const String &pathArg) {
  String path = resolvePathFlexible(pathArg);
  File f = LittleFS.open(path, "r");
  if (!f) { terminalPrint("stat: not found"); return; }
  terminalPrint("path: " + path);
  terminalPrint(String("type: ") + (f.isDirectory() ? "directory" : "file"));
  terminalPrint("size: " + String((unsigned long)f.size()));
  f.close();
}

void cmdDu(const String &pathArg) {
  String path = resolvePath(pathArg.length() ? pathArg : ".");
  File f = LittleFS.open(path, "r");
  if (!f) { terminalPrint("du: not found"); return; }
  if (!f.isDirectory()) {
    terminalPrint(path + " " + String((unsigned long)f.size()));
    f.close();
    return;
  }
  unsigned long total = 0;
  File e = f.openNextFile();
  while (e) {
    total += (unsigned long)e.size();
    e.close();
    e = f.openNextFile();
  }
  f.close();
  terminalPrint(path + " " + String(total));
}

void cmdHeadTail(const String &args, bool tail) {
  int sp = args.indexOf(' ');
  String fileArg = sp < 0 ? args : args.substring(0, sp);
  int n = 5;
  if (sp >= 0) {
    String rest = args.substring(sp + 1); rest.trim();
    if (rest.length()) n = rest.toInt();
    if (n < 1) n = 1;
    if (n > 10) n = 10;
  }
  String path = resolvePathFlexible(fileArg);
  File f = LittleFS.open(path, "r");
  if (!f) { terminalPrint(tail ? "tail: file not found" : "head: file not found"); return; }
  String lines[10]; int count = 0;
  while (f.available() && count < 10) {
    lines[count++] = f.readStringUntil('\n');
  }
  f.close();
  int start = tail ? max(0, count - n) : 0;
  int end = tail ? count : min(count, n);
  for (int i = start; i < end; ++i) { lines[i].trim(); terminalPrint(lines[i]); }
}

void cmdWc(const String &pathArg) {
  String path = resolvePathFlexible(pathArg);
  File f = LittleFS.open(path, "r");
  if (!f) { terminalPrint("wc: file not found"); return; }
  unsigned long bytes = 0, lines = 0, words = 0;
  bool inWord = false;
  while (f.available()) {
    int c = f.read();
    if (c < 0) break;
    ++bytes;
    if (c == '\n') ++lines;
    bool ws = (c==' ' || c=='\t' || c=='\n' || c=='\r');
    if (!ws && !inWord) { ++words; inWord = true; }
    if (ws) inWord = false;
  }
  f.close();
  terminalPrint("lines=" + String(lines) + " words=" + String(words) + " bytes=" + String(bytes));
}

void cmdFind(const String &args) {
  int sp = args.indexOf(' ');
  if (sp < 0) { terminalPrint("find <text> <file>"); return; }
  String needle = args.substring(0, sp); String fileArg = args.substring(sp + 1); needle.trim(); fileArg.trim();
  String path = resolvePathFlexible(fileArg);
  File f = LittleFS.open(path, "r");
  if (!f) { terminalPrint("find: file not found"); return; }
  int lineNo = 0, hits = 0;
  while (f.available()) {
    String line = f.readStringUntil('\n'); ++lineNo;
    if (line.indexOf(needle) >= 0) { terminalPrint(String(lineNo) + ": " + line); if (++hits >= 10) break; }
  }
  f.close();
  if (!hits) terminalPrint("no matches");
}

void cmdHash(const String &pathArg) {
  String path = resolvePathFlexible(pathArg);
  File f = LittleFS.open(path, "r");
  if (!f) { terminalPrint("hash: file not found"); return; }
  uint32_t h = 2166136261UL;
  while (f.available()) { h ^= (uint8_t)f.read(); h *= 16777619UL; }
  f.close();
  char buf[16]; snprintf(buf, sizeof(buf), "%08lx", (unsigned long)h);
  terminalPrint(String("fnv1a32: ") + buf);
}

void cmdMkdirP(String path) {
  path.trim();
  if (!path.length()) { terminalPrint("mkdirp <path>"); return; }
  if (!path.startsWith("/")) {
    if (currentDir == "/") path = "/" + path;
    else path = currentDir + "/" + path;
  }
  while (path.indexOf("//") >= 0) path.replace("//", "/");
  String cur = "";
  for (int i = 0; i < (int)path.length(); ++i) {
    if (path[i] == '/') {
      if (cur.length() && !LittleFS.exists(cur)) LittleFS.mkdir(cur);
    } else cur += path[i];
  }
  if (!LittleFS.exists(path)) LittleFS.mkdir(path);
  terminalPrint(LittleFS.exists(path) ? "mkdirp: ok" : "mkdirp: failed");
}

void cmdFreeFs() {
  size_t total = LittleFS.totalBytes();
  size_t used = LittleFS.usedBytes();
  terminalPrint("FS total=" + String((unsigned long)total));
  terminalPrint("FS used=" + String((unsigned long)used));
  terminalPrint("FS free=" + String((unsigned long)(total-used)));
}

void cmdSetBrightness(const String &arg) {
  int v = arg.toInt();
  setBrightness(v);
  terminalPrint("brightness=" + String(brightness));
}

void cmdRepeat(String args) {
  int sp = args.indexOf(' ');
  if (sp < 0) { terminalPrint("repeat <count> <text>"); return; }
  int n = args.substring(0, sp).toInt();
  if (n < 1) n = 1; if (n > 10) n = 10;
  String text = args.substring(sp + 1); text.trim();
  for (int i=0;i<n;++i) terminalPrint(text);
}

void cmdCalc(String expr) {
  expr.trim();
  int p = -1; char op = 0;
  for (int i=1;i<(int)expr.length()-1;++i) {
    if (expr[i]=='+'||expr[i]=='-'||expr[i]=='*'||expr[i]=='/') { p=i; op=expr[i]; break; }
  }
  if (p < 0) { terminalPrint("calc <a> [+|-|*|/] <b>"); return; }
  double a = expr.substring(0,p).toFloat(); double b = expr.substring(p+1).toFloat(); double r=0;
  if (op=='+') r=a+b; else if (op=='-') r=a-b; else if (op=='*') r=a*b; else { if (b==0) { terminalPrint("calc: division by zero"); return; } r=a/b; }
  terminalPrint(String(r, 6));
}


void cmdExists(const String &arg) {
  String path=resolvePath(arg);
  if(!path.length()){ terminalPrint("exists <file>"); return; }
  terminalPrint(LittleFS.exists(path) ? "yes" : "no");
}

void cmdSize(const String &arg) {
  String path=resolvePathFlexible(arg);
  File f=LittleFS.open(path,"r");
  if(!f){ terminalPrint("size: file not found"); return; }
  terminalPrint(String((unsigned long)f.size())+" bytes");
  f.close();
}

void cmdReadByte(const String &arg) {
  String path=resolvePathFlexible(arg);
  File f=LittleFS.open(path,"r");
  if(!f){ terminalPrint("read: file not found"); return; }
  String out="";
  while(f.available() && out.length()<240) out+=(char)f.read();
  f.close();
  terminalPrint(out);
}

void cmdUpperLower(String args, bool upper) {
  args.trim();
  if(!args.length()){ terminalPrint(upper?"upper <text>":"lower <text>"); return; }
  if(upper) args.toUpperCase(); else args.toLowerCase();
  terminalPrint(args);
}

void cmdReverse(String args) {
  args.trim();
  String out=""; out.reserve(args.length());
  for(int i=(int)args.length()-1;i>=0;--i) out+=args[i];
  terminalPrint(out);
}

void cmdCount(String args) {
  args.trim();
  if(!args.length()){ terminalPrint("count <text>"); return; }
  int chars=(int)args.length(), words=0; bool inWord=false;
  for(size_t i=0;i<args.length();++i){ bool ws=(args[i]==' '||args[i]=='\t'); if(!ws&&!inWord){words++;inWord=true;} if(ws) inWord=false; }
  terminalPrint("chars="+String(chars)+" words="+String(words));
}

void cmdChipId() {
  uint64_t id=ESP.getEfuseMac();
  char buf[24]; snprintf(buf,sizeof(buf),"%04X%08X",(unsigned)((id>>32)&0xFFFF),(unsigned)(id&0xFFFFFFFF));
  terminalPrint(String("chip-id: ")+buf);
}

void cmdNetworkInfo() {
  if(WiFi.status()!=WL_CONNECTED){ terminalPrint("WiFi disconnected"); return; }
  terminalPrint("ssid="+WiFi.SSID());
  terminalPrint("ip="+WiFi.localIP().toString());
  terminalPrint("gateway="+WiFi.gatewayIP().toString());
  terminalPrint("subnet="+WiFi.subnetMask().toString());
  terminalPrint("dns="+WiFi.dnsIP().toString());
  terminalPrint("rssi="+String(WiFi.RSSI())+" dBm");
}

void cmdCpu() {
  terminalPrint("cpu="+String((unsigned long)ESP.getCpuFreqMHz())+" MHz");
  terminalPrint("cores="+String((int)ESP.getChipCores()));
}











void cmdMiniOSTasks() {
  UBaseType_t count = uxTaskGetNumberOfTasks();
  TaskStatus_t *tasks = (TaskStatus_t*)malloc(count * sizeof(TaskStatus_t));
  if (!tasks) { terminalPrint("minios tasks: out of memory"); return; }
  UBaseType_t got = uxTaskGetSystemState(tasks, count, nullptr);
  terminalPrint("FreeRTOS tasks: " + String((unsigned long)got));
  for (UBaseType_t i = 0; i < got; ++i) {
    terminalPrint(String(tasks[i].pcTaskName) + " state=" + String((int)tasks[i].eCurrentState) + " stack=" + String((unsigned long)tasks[i].usStackHighWaterMark));
  }
  free(tasks);
}

// ========================= MINIOS SYSTEM COMMANDS =========================

static void cmdMiniOS(String args) {
  args.trim();
  String lower = args;
  lower.toLowerCase();

  if (!lower.length() || lower == "help" || lower == "?") {
    terminalPrint("MiniOS system commands:");
    terminalPrint("minios ver : show MiniOS version");
    terminalPrint("minios netinfo : show WiFi network information");
    terminalPrint("minios flash : show flash information");
    terminalPrint("minios fs : show LittleFS storage");
    terminalPrint("minios heap : show free RAM");
    terminalPrint("minios uptime : show uptime");
    terminalPrint("minios board : show board information");
    terminalPrint("minios chipid : show chip ID");
    terminalPrint("minios cpu : show CPU information");
    terminalPrint("minios resetinfo : show reset reason");
    terminalPrint("minios date : show synchronized date/time");
    terminalPrint("minios clock : show date/time and uptime");
    terminalPrint("minios tasks : show FreeRTOS tasks");
    terminalPrint("minios webdev true|false : enable/disable WebDev browser tools (terminal + explorer + system info)");
    terminalPrint("minios openai key <KEY> : save OpenAI key in NVS");
    terminalPrint("minios openai key status|clear");
    return;
  }

  if (lower == "ver" || lower == "version") {
    terminalPrint(String("MiniOS ") + MINIOS_VERSION);
    terminalPrint("ESP32-C6");
    return;
  }

  if (lower == "netinfo") {
    cmdNetworkInfo();
    return;
  }

  if (lower == "flash") {
    cmdFlash();
    return;
  }

  if (lower == "fs") {
    cmdFreeFs();
    return;
  }

  if (lower == "heap") {
    cmdFree();
    return;
  }

  if (lower == "uptime") {
    printUptime();
    return;
  }

  if (lower == "board") {
    cmdBoard();
    return;
  }

  if (lower == "chipid") {
    cmdChipId();
    return;
  }

  if (lower == "cpu") {
    cmdCpu();
    return;
  }

  if (lower.startsWith("groq key ")) {
    String key = args.substring(9);
    key.trim();
    if (!key.length()) {
      terminalPrint("usage: minios groq key <KEY>");
      return;
    }
    if (!groqPrefsReady) {
      terminalPrint("minios groq: NVS storage unavailable");
      return;
    }
    saveGroqApiKey(key);
    terminalPrint("Groq API key saved");
    return;
  }

  if (lower == "groq key") {
    terminalPrint("usage: minios groq key <KEY>");
    return;
  }

  if (lower == "openai key status") {
    terminalPrint(savedOpenAIApiKey().length() ? "OpenAI key configured" : "OpenAI key missing");
    return;
  }

  if (lower == "openai key clear") {
    if (!openaiPrefsReady) { terminalPrint("OpenAI NVS unavailable"); return; }
    openaiPrefs.remove("key");
    terminalPrint("NVS key removed; firmware key remains active");
    return;
  }

  if (lower.startsWith("openai key ")) {
    String key = args.substring(11);
    key.trim();
    if (!key.length()) {
      terminalPrint("usage: minios openai key <KEY>");
      return;
    }
    if (!openaiPrefsReady) {
      terminalPrint("minios openai: NVS storage unavailable");
      return;
    }
    if (!key.startsWith("sk-")) {
      terminalPrint("OpenAI key format invalid (expected sk-...)");
      return;
    }
    saveOpenAIApiKey(key);
    terminalPrint("NVS key saved; firmware key has priority");
    return;
  }

  if (lower == "openai key") {
    terminalPrint("usage: minios openai key <KEY>");
    return;
  }

  if (lower == "resetinfo") {
    cmdResetInfo();
    return;
  }

  if (lower == "date") {
    cmdDateNow();
    return;
  }

  if (lower == "clock") {
    cmdClock();
    return;
  }

  if (lower == "tasks") {
    cmdMiniOSTasks();
    return;
  }

  if (lower.startsWith("webdev ")) {
    String value = lower.substring(7); value.trim();
    if (value == "true") {
      webDevEnabled = true;
      if (WiFi.status() == WL_CONNECTED && !websiteServerRunning) startWebsiteServer();
      terminalPrint("webdev=true");
      if (WiFi.status() == WL_CONNECTED) terminalPrint("http://" + WiFi.localIP().toString() + "/");
      else terminalPrint("WiFi not connected");
      return;
    }
    if (value == "false") {
      webDevEnabled = false;
      terminalPrint("webdev=false");
      return;
    }
    terminalPrint("usage: minios webdev true|false");
    return;
  }

  terminalPrint("unknown minios command");
  terminalPrint("use: minios help");
}


// ========================= DAILY TOOLS / DIAGNOSTICS =========================
static const char *NOTES_FILE = "/minios_notes.txt";
static const char *TODO_FILE = "/minios_todo.txt";
static const char *TODO_TMP_FILE = "/minios_todo.tmp";
static bool reminderActive = false;
static uint32_t reminderStart = 0;
static uint32_t reminderDuration = 0;
static bool stopwatchRunning = false;
static uint32_t stopwatchStarted = 0;
static uint32_t stopwatchElapsed = 0;

void cmdQuickStatus() {
  terminalPrint("-- MiniOS " + String(MINIOS_VERSION) + " / ESP32-C6 --");
  terminalPrint("Uptime " + String(millis() / 1000UL) + " seconds");
  terminalPrint("Free RAM " + String(ESP.getFreeHeap() / 1024UL) + " KB");
  terminalPrint("Min RAM  " + String(ESP.getMinFreeHeap() / 1024UL) + " KB");
  if (WiFi.status() == WL_CONNECTED) {
    terminalPrint("WiFi " + WiFi.SSID() + " (" + String(WiFi.RSSI()) + " dBm)");
    terminalPrint("IP " + WiFi.localIP().toString());
  } else terminalPrint("WiFi offline");
  terminalPrint(String("BLE keyboard ") + (bleKeyboardConnected ? "online" : "offline"));
  terminalPrint("LittleFS " + String(LittleFS.usedBytes() / 1024UL) + "/" + String(LittleFS.totalBytes() / 1024UL) + " KB");
}

void cmdNetworkTools(String args) {
  args.trim();
  String low = args; low.toLowerCase();
  if (low == "netinfo") { cmdNetworkInfo(); return; }
  if (low == "wifi quality") {
    if (WiFi.status() != WL_CONNECTED) { terminalPrint("WiFi offline"); return; }
    int rssi = WiFi.RSSI();
    const char *quality = rssi >= -55 ? "excellent" : rssi >= -67 ? "good" : rssi >= -75 ? "fair" : "weak";
    terminalPrint("Signal " + String(rssi) + " dBm (" + quality + ")");
    return;
  }
  if (low == "wifi mac") {
    terminalPrint("WiFi MAC: " + WiFi.macAddress());
    return;
  }
  if (low.startsWith("dns ")) {
    if (WiFi.status() != WL_CONNECTED) { terminalPrint("Connect WiFi first"); return; }
    String host = args.substring(4); host.trim();
    if (host.startsWith("https://")) host.remove(0, 8);
    else if (host.startsWith("http://")) host.remove(0, 7);
    int slash = host.indexOf('/'); if (slash >= 0) host = host.substring(0, slash);
    if (!host.length() || host.length() > 253 || host.indexOf(' ') >= 0) {
      terminalPrint("Usage: dns example.com"); return;
    }
    IPAddress resolved;
    if (WiFi.hostByName(host.c_str(), resolved) == 1)
      terminalPrint(host + " -> " + resolved.toString());
    else terminalPrint("DNS failed: " + host);
    return;
  }
  terminalPrint("Usage: dns <host> | netinfo | wifi quality | wifi mac");
}

void cmdNotes(String args) {
  args.trim();
  String low = args; low.toLowerCase();
  if (low == "" || low == "list") {
    File f = LittleFS.open(NOTES_FILE, "r");
    if (!f) { terminalPrint("No notes. Try: notes add <text>"); return; }
    int n = 0;
    while (f.available() && n < 80) {
      String line = f.readStringUntil('\n'); line.trim();
      if (line.length()) terminalPrint(String(++n) + ". " + line);
    }
    f.close();
    if (!n) terminalPrint("Notes are empty");
    return;
  }
  if (low == "clear yes") {
    LittleFS.remove(NOTES_FILE);
    terminalPrint("Notes cleared"); return;
  }
  if (low == "clear") { terminalPrint("To confirm: notes clear yes"); return; }
  if (low.startsWith("add ")) {
    String note = args.substring(4); note.trim();
    note.replace("\n", " "); note.replace("\r", " ");
    if (!note.length() || note.length() > 180) { terminalPrint("Note must be 1..180 characters"); return; }
    File check = LittleFS.open(NOTES_FILE, "r");
    size_t bytes = check ? check.size() : 0;
    if (check) check.close();
    if (bytes + note.length() + 1 > 8192) { terminalPrint("Notes full (8 KB)"); return; }
    File file = LittleFS.open(NOTES_FILE, "a");
    if (!file) { terminalPrint("Notes: storage unavailable"); return; }
    size_t written = file.println(note);
    file.close();
    terminalPrint(written ? "Note saved" : "Write failed");
    return;
  }
  terminalPrint("notes add <text> | notes list | notes clear yes");
}

// Todo records use 0|task and 1|task. All changes are written to a temp file.
void cmdTodo(String args) {
  args.trim(); String low = args; low.toLowerCase();
  if (low == "" || low == "list") {
    File f = LittleFS.open(TODO_FILE, "r");
    if (!f) { terminalPrint("No tasks. Try: todo add <text>"); return; }
    int n = 0, remaining = 0;
    while (f.available() && n < 40) {
      String line = f.readStringUntil('\n'); line.trim();
      if (line.length() < 3 || line[1] != '|') continue;
      ++n;
      if (line[0] != '1') ++remaining;
      terminalPrint(String(n) + (line[0] == '1' ? " [x] " : " [ ] ") + line.substring(2));
    }
    f.close();
    terminalPrint(String(remaining) + " open / " + String(n) + " total");
    return;
  }
  if (low == "clear yes") { LittleFS.remove(TODO_FILE); terminalPrint("All tasks cleared"); return; }
  if (low == "clear") { terminalPrint("To confirm: todo clear yes"); return; }
  if (low.startsWith("add ")) {
    String task = args.substring(4); task.trim();
    task.replace("\n", " "); task.replace("\r", " ");
    if (task.length() < 1 || task.length() > 150) { terminalPrint("Task must be 1..150 characters"); return; }
    File check = LittleFS.open(TODO_FILE, "r");
    size_t used = 0; int count = 0;
    if (check) {
      used = check.size();
      while (check.available()) { String line = check.readStringUntil('\n'); if (line.length() >= 3) ++count; }
      check.close();
    }
    if (count >= 40 || used + task.length() + 3 > 8192) { terminalPrint("Todo list full (40 tasks / 8 KB)"); return; }
    File f = LittleFS.open(TODO_FILE, "a");
    if (!f) { terminalPrint("Todo: storage unavailable"); return; }
    bool ok = f.println("0|" + task) > 0; f.close();
    terminalPrint(ok ? "Task added" : "Write failed");
    return;
  }
  bool done = low.startsWith("done ");
  bool undo = low.startsWith("undo ");
  bool rem = low.startsWith("rm ");
  if (done || undo || rem) {
    String ntext = args.substring(done ? 5 : undo ? 5 : 3); ntext.trim();
    int target = ntext.toInt();
    if (target < 1 || target > 40 || String(target) != ntext) { terminalPrint("Use task number from 'todo list'"); return; }
    File source = LittleFS.open(TODO_FILE, "r");
    if (!source) { terminalPrint("No tasks"); return; }
    File temp = LittleFS.open(TODO_TMP_FILE, "w");
    if (!temp) { source.close(); terminalPrint("Cannot write todo changes"); return; }
    int n = 0; bool found = false; bool ok = true;
    while (source.available()) {
      String line = source.readStringUntil('\n'); line.trim();
      if (line.length() < 3 || line[1] != '|') continue;
      ++n;
      if (n == target) {
        found = true;
        if (rem) continue;
        line.setCharAt(0, done ? '1' : '0');
      }
      if (temp.println(line) == 0) { ok = false; break; }
    }
    source.close(); temp.close();
    if (!found || !ok) { LittleFS.remove(TODO_TMP_FILE); terminalPrint(found ? "Write failed" : "Task number not found"); return; }
    // Keep original file if the temporary write failed; rename only on success.
    LittleFS.remove(TODO_FILE);
    if (LittleFS.rename(TODO_TMP_FILE, TODO_FILE)) terminalPrint(rem ? "Task removed" : done ? "Task completed" : "Task reopened");
    else terminalPrint("Rename failed; check /minios_todo.tmp");
    return;
  }
  terminalPrint("todo add <task> | list | done <n>");
  terminalPrint("todo undo <n> | rm <n> | clear yes");
}

void cmdReminder(String args) {
  args.trim(); String low = args; low.toLowerCase();
  if (low == "status" || low.length() == 0) {
    if (!reminderActive) terminalPrint("No timer running. Try: timer 60");
    else {
      uint32_t elapsed = (uint32_t)(millis() - reminderStart);
      uint32_t left = elapsed < reminderDuration ? reminderDuration - elapsed : 0;
      terminalPrint("Timer: " + String((left + 999) / 1000UL) + " seconds left");
    }
    return;
  }
  if (low == "cancel" || low == "stop") { reminderActive = false; terminalPrint("Timer cancelled"); return; }
  uint32_t seconds = (uint32_t)low.toInt();
  if (!seconds || seconds > 86400UL || String(seconds) != low) {
    terminalPrint("Usage: timer <1..86400 seconds> | status | cancel"); return;
  }
  reminderStart = millis(); reminderDuration = seconds * 1000UL; reminderActive = true;
  terminalPrint("Timer started: " + String(seconds) + " seconds");
}

void cmdStopwatch(String args) {
  args.trim(); args.toLowerCase();
  if (args == "start") {
    if (!stopwatchRunning) { stopwatchStarted = millis(); stopwatchRunning = true; }
    terminalPrint("Stopwatch running"); return;
  }
  if (args == "stop" || args == "pause") {
    if (stopwatchRunning) { stopwatchElapsed += (uint32_t)(millis() - stopwatchStarted); stopwatchRunning = false; }
  } else if (args == "reset") {
    stopwatchElapsed = 0; stopwatchStarted = millis(); stopwatchRunning = false;
  } else if (args != "" && args != "status") {
    terminalPrint("stopwatch start|stop|reset|status"); return;
  }
  uint32_t total = stopwatchElapsed + (stopwatchRunning ? (uint32_t)(millis() - stopwatchStarted) : 0);
  uint32_t sec = total / 1000UL;
  terminalPrint("Stopwatch " + String(sec / 60UL) + "m " + String(sec % 60UL) + "s " + String(total % 1000UL) + "ms" + (stopwatchRunning ? " [RUN]" : " [STOP]"));
}

void updateReminder() {
  if (!reminderActive) return;
  if ((uint32_t)(millis() - reminderStart) < reminderDuration) return;
  reminderActive = false;
  terminalPrint("[TIMER] Finished!");
  if (screen == TERMINAL) drawTerminal();
  showConnectionPopup("Timer finished!");
}

void printQuickHelp(String group) {
  group.trim(); group.toLowerCase();
  if (group == "" || group == "quick") {
    terminalPrint("MiniOS " + String(MINIOS_VERSION) + " - QUICK HELP");
    terminalPrint("status, netinfo, wifi quality, dns <host>");
    terminalPrint("notes, todo, timer, stopwatch");
    terminalPrint("script demo | script run demo");
    terminalPrint("uuid, password, random, diskcheck");
    terminalPrint("chat <question>, website, explorer");
    terminalPrint("help tools | help network | help files");
    terminalPrint("help all : full legacy command list");
  } else if (group == "tools") {
    terminalPrint("SYSTEM: status, free, uptime, date, clock");
    terminalPrint("NOTES: notes add <text> | list | clear yes");
    terminalPrint("TODO: todo add <text> | list | done <n>");
    terminalPrint("todo undo <n> | rm <n> | clear yes");
    terminalPrint("TIMER: timer <seconds> | status | cancel");
    terminalPrint("STOPWATCH: start | stop | reset | status");
    terminalPrint("SCRIPT: script help | demo | list | run");
    terminalPrint("TOOLS: uuid | password [n] | random a b");
    terminalPrint("hex <n> | binary <n> | diskcheck");
  } else if (group == "network") {
    terminalPrint("wifi status | scan | quality | mac | ip");
    terminalPrint("wifi connect <ssid> <password>");
    terminalPrint("wifi saved | forget | off | rssi");
    terminalPrint("netinfo | dns <host> | ping <host>");
    terminalPrint("wifi gateway | subnet | dns | channel");
    terminalPrint("minios webdev true : browser tools");
  } else if (group == "files") {
    terminalPrint("ls, cd, pwd, tree, cat, edit, explorer");
    terminalPrint("mkdir, touch, write, append, cp, rename");
    terminalPrint("rm, rmdir, df, stat, du, head, tail");
    terminalPrint("pkg help : package tools");
  } else terminalPrint("Unknown help topic. Try: help quick");
}


// ========================= MINISCRIPT 1.0 =========================
// Tiny, cooperative integer language. Scripts live in /scripts/*.ms on LittleFS.
// No arbitrary native-code execution, shell access or unrestricted GPIO access.
static const uint8_t MS_MAX_LINES = 96;
static const uint8_t MS_MAX_VARS = 12;
static const uint8_t MS_MAX_NEST = 8;
static const uint32_t MS_MAX_STEPS = 4000;
static const uint32_t MS_MAX_WALL_MS = 180000UL;
static String msLines[MS_MAX_LINES];
static String msVarNames[MS_MAX_VARS];
static int32_t msVarValues[MS_MAX_VARS];
static uint8_t msVarCount = 0, msLineCount = 0, msDepth = 0;
static uint8_t msRepeatLine[MS_MAX_NEST];
static uint32_t msRepeatRemaining[MS_MAX_NEST];
static bool msRunning = false, msSleeping = false;
static uint8_t msPC = 0;
static uint32_t msWakeAt = 0, msStartedAt = 0, msStepCount = 0;
static String msActiveName;

bool msNameValid(const String &name) {
  if (name.length() < 1 || name.length() > 20) return false;
  for (size_t i = 0; i < name.length(); ++i) {
    char c = name[i];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
          (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
  }
  return true;
}
String msFilePath(String name) { return "/scripts/" + name + ".ms"; }
void msStop(const String &message) {
  msRunning = false; msSleeping = false;
  if (message.length()) terminalPrint("[MiniScript] " + message);
}
int msVarIndex(const String &key) {
  for (uint8_t i = 0; i < msVarCount; ++i)
    if (msVarNames[i] == key) return i;
  return -1;
}
bool msVarValid(const String &key) {
  if (key.length() < 1 || key.length() > 15) return false;
  if (!isalpha((unsigned char)key[0]) && key[0] != '_') return false;
  for (size_t i = 1; i < key.length(); ++i)
    if (!isalnum((unsigned char)key[i]) && key[i] != '_') return false;
  return true;
}
bool msSetVar(const String &name, int32_t value) {
  if (!msVarValid(name)) return false;
  int idx = msVarIndex(name);
  if (idx < 0) {
    if (msVarCount >= MS_MAX_VARS) return false;
    idx = msVarCount++;
    msVarNames[idx] = name;
  }
  msVarValues[idx] = value;
  return true;
}
// Tokens: signed decimal integers or existing variables, optionally prefixed by $.
bool msValue(String token, int32_t &out) {
  token.trim();
  if (token.startsWith("$")) token.remove(0, 1);
  if (token.length() == 0) return false;
  int idx = msVarIndex(token);
  if (idx >= 0) { out = msVarValues[idx]; return true; }
  const char *p = token.c_str();
  bool negative = (*p == '-');
  if (negative || *p == '+') ++p;
  if (!*p) return false;
  for (const char *q = p; *q; ++q) if (*q < '0' || *q > '9') return false;
  long long v = strtoll(token.c_str(), nullptr, 10);
  if (v < INT32_MIN || v > INT32_MAX) return false;
  out = (int32_t)v;
  return true;
}
// Replace $var tokens in a PRINT line.
String msInterpolate(const String &source) {
  String result;
  result.reserve(source.length() + 20);
  for (size_t i = 0; i < source.length() && result.length() < 230; ) {
    if (source[i] != '$') { result += source[i++]; continue; }
    size_t begin = i + 1, end = begin;
    while (end < source.length() && (isalnum((unsigned char)source[end]) || source[end] == '_')) ++end;
    if (end == begin) { result += source[i++]; continue; }
    int idx = msVarIndex(source.substring(begin, end));
    if (idx < 0) result += source.substring(i, end);
    else result += String(msVarValues[idx]);
    i = end;
  }
  return result;
}
// Jump over an entire nested IF/REPEAT block. Caller passes the block opener.
int msMatchingEnd(int start, bool repeat) {
  int nest = 0;
  for (int i = start + 1; i < msLineCount; ++i) {
    String x = msLines[i]; x.trim(); x.toUpperCase();
    if (x.startsWith("REPEAT ") || x.startsWith("IF ")) ++nest;
    else if (x == "END" || x == "ENDIF") {
      if (!nest) return x == (repeat ? "END" : "ENDIF") ? i : -1;
      --nest;
    }
  }
  return -1;
}
// Turn beginner-friendly MiniScript into the original safe VM instructions.
// The old uppercase syntax is left intact for existing *.ms files.
String msEasyLine(String line) {
  line.trim();
  String low = line; low.toLowerCase();
  // print("Text", variable) and print(variable) are intentionally simple:
  // arguments are strings, integers or names (no arbitrary expressions).
  if (low.startsWith("print(") && line.endsWith(")")) {
    String inside = line.substring(6, line.length() - 1);
    String out = "PRINT ";
    String part; char quote = 0;
    for (size_t i = 0; i <= inside.length(); ++i) {
      char ch = i == inside.length() ? ',' : inside[i];
      if (quote) {
        if (ch == quote) quote = 0;
        part += ch;
      } else if (ch == '\'' || ch == '"') {
        quote = ch; part += ch;
      } else if (ch == ',') {
        part.trim();
        if (part.length()) {
          bool str = part.length() >= 2 &&
              ((part[0] == '"' && part[part.length()-1] == '"') ||
               (part[0] == '\'' && part[part.length()-1] == '\''));
          if (str) part = part.substring(1, part.length()-1);
          else if (msVarValid(part)) part = "$" + part;
          if (out.length() > 6) out += " ";
          out += part;
        }
        part = "";
      } else part += ch;
    }
    if (quote) return line; // Invalid quote will be reported as an unknown instruction.
    return out;
  }
  if ((low.startsWith("wait(") || low.startsWith("sleep(")) && line.endsWith(")")) {
    int open = line.indexOf('(');
    return "WAIT " + line.substring(open + 1, line.length() - 1);
  }
  if (low == "stop()" || low == "exit()") return "STOP";
  if (low.startsWith("repeat(") && line.endsWith(")"))
    return "REPEAT " + line.substring(7, line.length()-1);
  if (low.startsWith("repeat ") && line.endsWith(":")) {
    line.remove(line.length()-1); return line;
  }
  if (low.startsWith("if ") && line.endsWith(":")) {
    line.remove(line.length()-1); return line;
  }
  if (low.startsWith("if (") && line.endsWith(")"))
    return "IF " + line.substring(4, line.length()-1);
  // x = 5, x += 1, x = x + 1, x = random(1, 10)
  int eq = line.indexOf('=');
  if (eq > 0 && !low.startsWith("if ") &&
      line.indexOf("==") < 0 && line.indexOf("!=") < 0 &&
      line.indexOf("<=") < 0 && line.indexOf(">=") < 0) {
    String lhs = line.substring(0, eq); lhs.trim();
    String rhs = line.substring(eq + 1); rhs.trim();
    if (lhs.length() && rhs.length()) {
      char assignmentOp = 0;
      char last = lhs[lhs.length()-1];
      if (last == '+' || last == '-' || last == '*' || last == '/' || last == '%') {
        assignmentOp = last; lhs.remove(lhs.length()-1); lhs.trim();
      }
      if (msVarValid(lhs)) {
        String operation;
        if (assignmentOp == '+') operation = "ADD ";
        if (assignmentOp == '-') operation = "SUB ";
        if (assignmentOp == '*') operation = "MUL ";
        if (assignmentOp == '/') operation = "DIV ";
        if (assignmentOp == '%') operation = "MOD ";
        if (assignmentOp) return operation + lhs + " " + rhs;
        String rLow = rhs; rLow.toLowerCase();
        if (rLow.startsWith("random(") && rhs.endsWith(")")) {
          String range = rhs.substring(7, rhs.length()-1);
          int comma = range.indexOf(',');
          if (comma >= 0) {
            String minimum = range.substring(0, comma), maximum = range.substring(comma + 1);
            minimum.trim(); maximum.trim();
            return "RAND " + lhs + " " + minimum + " " + maximum;
          }
        }
        // Common beginner idiom: x = x + 1 / x = x-1, etc.
        if (rhs.startsWith(lhs)) {
          String tail = rhs.substring(lhs.length()); tail.trim();
          if (tail.length() >= 2) {
            char op = tail[0]; String value = tail.substring(1); value.trim();
            if (value.length()) {
              if (op == '+') return "ADD " + lhs + " " + value;
              if (op == '-') return "SUB " + lhs + " " + value;
              if (op == '*') return "MUL " + lhs + " " + value;
              if (op == '/') return "DIV " + lhs + " " + value;
              if (op == '%') return "MOD " + lhs + " " + value;
            }
          }
        }
        return "SET " + lhs + " " + rhs;
      }
    }
  }
  return line;
}

bool msLoad(String name) {
  if (!msNameValid(name)) { terminalPrint("Script name: 1-20 letters/digits/_/-"); return false; }
  String path = msFilePath(name);
  File f = LittleFS.open(path, "r");
  if (!f || f.isDirectory()) { if (f) f.close(); terminalPrint("Script not found: " + name); return false; }
  if (f.size() > 8192) { f.close(); terminalPrint("Script too large (8 KB max)"); return false; }
  msLineCount = 0;
  while (f.available()) {
    String line = f.readStringUntil('\n');
    line.replace("\r", ""); line.trim();
    if (!line.length() || line.startsWith("#") || line.startsWith("//")) continue;
    if (line.length() > 180 || msLineCount >= MS_MAX_LINES) {
      f.close(); terminalPrint("Max 96 commands / 180 chars each"); msLineCount = 0; return false;
    }
    msLines[msLineCount++] = msEasyLine(line);
  }
  f.close();
  // Preflight structurally matched blocks, including crossed IF/REPEAT endings.
  char blocks[MS_MAX_NEST]; uint8_t depth = 0;
  for (uint8_t i = 0; i < msLineCount; ++i) {
    String x = msLines[i]; x.toUpperCase();
    if (x.startsWith("IF ") || x.startsWith("REPEAT ")) {
      if (depth >= MS_MAX_NEST) { terminalPrint("Too many nested blocks"); return false; }
      blocks[depth++] = x.startsWith("IF ") ? 'I' : 'R';
    } else if (x == "END" || x == "ENDIF") {
      // Short END also closes IF; legacy ENDIF remains supported.
      if (x == "END" && depth && blocks[depth - 1] == 'I') {
        msLines[i] = "ENDIF"; x = "ENDIF";
      }
      char expect = x == "ENDIF" ? 'I' : 'R';
      if (!depth || blocks[--depth] != expect) {
        terminalPrint("Block mismatch on line " + String(i + 1)); return false;
      }
    }
  }
  if (depth) { terminalPrint("Missing END / ENDIF"); return false; }
  msVarCount = msPC = msDepth = 0;
  msStepCount = 0; msSleeping = false; msActiveName = name;
  msStartedAt = millis(); msRunning = true;
  terminalPrint("[MiniScript] Running " + name + " (" + String(msLineCount) + " lines)");
  return true;
}
void msFail(const String &message) {
  msStop("Line " + String(msPC + 1) + ": " + message);
}
// Execute a few instructions per main-loop iteration so UI and network stay responsive.
void updateMiniScript() {
  if (!msRunning) return;
  if ((uint32_t)(millis() - msStartedAt) > MS_MAX_WALL_MS) { msStop("Time limit (180s)"); return; }
  if (msSleeping) {
    if ((int32_t)(millis() - msWakeAt) < 0) return;
    msSleeping = false;
  }
  for (int budget = 0; budget < 4 && msRunning && !msSleeping; ++budget) {
    if (msPC >= msLineCount) { msStop("Finished (" + String(msStepCount) + " steps)"); return; }
    if (++msStepCount > MS_MAX_STEPS) { msStop("Instruction limit (4000)"); return; }
    String line = msLines[msPC];
    int space = line.indexOf(' ');
    String op = space < 0 ? line : line.substring(0, space);
    String args = space < 0 ? "" : line.substring(space + 1);
    op.toUpperCase(); args.trim();
    if (op == "PRINT") { terminalPrint(msInterpolate(args)); ++msPC; }
    else if (op == "SET" || op == "LET" || op == "ADD" || op == "SUB" ||
             op == "MUL" || op == "DIV" || op == "MOD") {
      int sep = args.indexOf(' ');
      if (sep < 1) { msFail("Use " + op + " var value"); return; }
      String name = args.substring(0, sep), rhs = args.substring(sep + 1); rhs.trim();
      if (rhs.startsWith("= ")) { rhs.remove(0, 2); rhs.trim(); }
      int32_t val = 0;
      if (!msValue(rhs, val) || !msVarValid(name)) { msFail("Invalid variable/value"); return; }
      int idx = msVarIndex(name);
      int32_t old = idx < 0 ? 0 : msVarValues[idx];
      int64_t answer = val;
      if (op == "ADD") answer = (int64_t)old + val;
      if (op == "SUB") answer = (int64_t)old - val;
      if (op == "MUL") answer = (int64_t)old * val;
      if (op == "DIV" || op == "MOD") {
        if (val == 0) { msFail("Division by zero"); return; }
        answer = op == "DIV" ? (int64_t)old / val : (int64_t)old % val;
      }
      if (answer < INT32_MIN || answer > INT32_MAX || !msSetVar(name, (int32_t)answer)) {
        msFail("Overflow or max 12 variables"); return;
      }
      ++msPC;
    }
    else if (op == "RAND") {
      int a = args.indexOf(' '), b = a < 0 ? -1 : args.indexOf(' ', a + 1);
      int32_t low, high;
      if (a < 1 || b < 0 || !msValue(args.substring(a + 1, b), low) ||
          !msValue(args.substring(b + 1), high) || high < low ||
          !msSetVar(args.substring(0, a), (int32_t)(low + (int64_t)(esp_random() % ((uint64_t)high - low + 1))))) {
        msFail("Use RAND name minimum maximum"); return;
      }
      ++msPC;
    }
    else if (op == "WAIT") {
      int32_t waitMs;
      if (!msValue(args, waitMs) || waitMs < 0 || waitMs > 30000) {
        msFail("WAIT accepts 0..30000 milliseconds"); return;
      }
      msWakeAt = millis() + (uint32_t)waitMs;
      ++msPC; msSleeping = (waitMs != 0);
    }
    else if (op == "REPEAT") {
      int32_t count;
      if (!msValue(args, count) || count < 0 || count > 1000) {
        msFail("REPEAT accepts 0..1000"); return;
      }
      if (count == 0) {
        int end = msMatchingEnd(msPC, true);
        if (end < 0) { msFail("Missing END"); return; }
        msPC = (uint8_t)(end + 1);
      } else {
        if (msDepth >= MS_MAX_NEST) { msFail("Nesting limit"); return; }
        msRepeatLine[msDepth] = msPC;
        msRepeatRemaining[msDepth] = (uint32_t)count;
        ++msDepth; ++msPC;
      }
    }
    else if (op == "END") {
      if (!msDepth) { msFail("Unexpected END"); return; }
      uint8_t top = msDepth - 1;
      if (--msRepeatRemaining[top]) msPC = msRepeatLine[top] + 1;
      else { --msDepth; ++msPC; }
    }
    else if (op == "IF") {
      int first = args.indexOf(' '), second = first < 0 ? -1 : args.indexOf(' ', first + 1);
      int32_t lhs, rhs;
      if (first < 0 || second < 0 || !msValue(args.substring(0, first), lhs) ||
          !msValue(args.substring(second + 1), rhs)) {
        msFail("Use IF x == 5 (also != < <= > >=)"); return;
      }
      String cmp = args.substring(first + 1, second);
      bool pass = cmp == "==" ? lhs == rhs : cmp == "!=" ? lhs != rhs :
                  cmp == ">" ? lhs > rhs : cmp == "<" ? lhs < rhs :
                  cmp == ">=" ? lhs >= rhs : cmp == "<=" ? lhs <= rhs : false;
      if (cmp != "==" && cmp != "!=" && cmp != ">" && cmp != "<" && cmp != ">=" && cmp != "<=") {
        msFail("Unknown IF operator"); return;
      }
      if (pass) ++msPC;
      else {
        int end = msMatchingEnd(msPC, false);
        if (end < 0) { msFail("Missing ENDIF"); return; }
        msPC = (uint8_t)(end + 1);
      }
    }
    else if (op == "ENDIF") ++msPC;
    else if (op == "CMD") {
      // Explicit whitelist: scripts cannot change firmware, expose credentials or recursively execute scripts.
      String allowed = args; allowed.toLowerCase();
      if (allowed == "status" || allowed == "free" || allowed == "uptime" ||
          allowed == "date" || allowed == "netinfo" || allowed == "wifi quality" ||
          allowed == "wifi mac" || allowed == "pwd" || allowed == "df") {
        executeCommand(args); ++msPC;
      } else { msFail("CMD not allowed (see script help)"); return; }
    }
    else if (op == "STOP") { msStop("Stopped by program"); return; }
    else { msFail("Unknown instruction: " + op); return; }
  }
}
void cmdMiniScript(String args) {
  args.trim();
  int split = args.indexOf(' ');
  String action = split < 0 ? args : args.substring(0, split);
  String rest = split < 0 ? "" : args.substring(split + 1);
  action.toLowerCase(); rest.trim();
  if (action == "" || action == "help") {
    terminalPrint("MiniScript: programs in /scripts/*.ms");
    terminalPrint("script demo | list | new <name>");
    terminalPrint("script add <name> <code line>");
    terminalPrint("script show|edit|run <name>");
    terminalPrint("script stop | status | vars");
    terminalPrint("script delete <name> yes");
    terminalPrint("EASY: print(\"Hello!\") | print(\"x:\", x)");
    terminalPrint("x = 1 | x += 1 | x = x + 1");
    terminalPrint("x = random(1, 10) | wait(500)");
    terminalPrint("repeat 5: ... end");
    terminalPrint("if x >= 3: ... end | stop()");
    terminalPrint("Old PRINT/SET/REPEAT/ENDIF also work");
    terminalPrint("Advanced: CMD status, wifi quality, pwd, df");
    terminalPrint("Max 96 lines, 12 vars, 4000 steps");
    return;
  }
  if (action == "stop") { msStop("Stopped by user"); return; }
  if (action == "status") {
    terminalPrint(msRunning ? "Running: " + msActiveName + " line " + String(msPC + 1) : "No script running");
    terminalPrint("Steps: " + String(msStepCount) + "/" + String(MS_MAX_STEPS)); return;
  }
  if (action == "vars") {
    if (!msVarCount) terminalPrint("No variables");
    for (uint8_t i = 0; i < msVarCount; ++i)
      terminalPrint(msVarNames[i] + " = " + String(msVarValues[i]));
    return;
  }
  if (action == "list") {
    if (!LittleFS.exists("/scripts")) { terminalPrint("No scripts yet. Try script demo"); return; }
    File dir = LittleFS.open("/scripts");
    if (!dir || !dir.isDirectory()) { terminalPrint("Cannot list /scripts"); return; }
    File file = dir.openNextFile(); int count = 0;
    while (file) {
      String name = String(file.name());
      if (name.endsWith(".ms")) { terminalPrint(name + " (" + String(file.size()) + " B)"); ++count; }
      file = dir.openNextFile();
    }
    dir.close(); if (!count) terminalPrint("No .ms files"); return;
  }
  if (action == "demo") {
    if (!LittleFS.exists("/scripts") && !LittleFS.mkdir("/scripts")) { terminalPrint("Cannot create /scripts"); return; }
    String path = msFilePath("demo");
    if (LittleFS.exists(path)) { terminalPrint("demo already exists: script run demo"); return; }
    File f = LittleFS.open(path, "w");
    if (!f) { terminalPrint("Cannot create demo"); return; }
    f.println("# MiniScript easy syntax demo");
    f.println("print(\"Hello MiniOS!\")");
    f.println("x = 0");
    f.println("repeat 5:");
    f.println("  x += 1");
    f.println("  print(\"Count:\", x)");
    f.println("  wait(500)");
    f.println("end");
    f.println("if x == 5:");
    f.println("  print(\"Done!\")");
    f.println("end");
    f.println("lucky = random(1, 100)");
    f.println("print(\"Lucky number:\", lucky)");
    f.close(); terminalPrint("Demo created. Run: script run demo"); return;
  }
  int space = rest.indexOf(' ');
  String name = space < 0 ? rest : rest.substring(0, space);
  if (!msNameValid(name)) { terminalPrint("Use script help / valid name 1..20"); return; }
  String path = msFilePath(name);
  if (action == "new") {
    if (!LittleFS.exists("/scripts") && !LittleFS.mkdir("/scripts")) { terminalPrint("Storage error"); return; }
    if (LittleFS.exists(path)) { terminalPrint("Already exists. Use script edit " + name); return; }
    File f = LittleFS.open(path, "w");
    if (!f) { terminalPrint("Cannot write script"); return; }
    f.println("# MiniScript program: " + name); f.println("print(\"Hello from " + name + "!\")");
    f.close(); terminalPrint("Created. Edit: script edit " + name); return;
  }
  if (action == "add") {
    String code = space < 0 ? "" : rest.substring(space + 1); code.trim();
    if (!code.length() || code.length() > 180 || !LittleFS.exists(path)) { terminalPrint("Usage: script add <existing-name> <code>"); return; }
    File check = LittleFS.open(path, "r");
    size_t size = check ? check.size() : 8192;
    if (check) check.close();
    if (size + code.length() + 2 > 8192) { terminalPrint("Script full (8 KB)"); return; }
    File f = LittleFS.open(path, "a");
    if (!f) { terminalPrint("Could not append"); return; }
    bool ok = f.println(code) > 0; f.close();
    terminalPrint(ok ? "Line added" : "Write failed"); return;
  }
  if (action == "show") {
    File f = LittleFS.open(path, "r");
    if (!f) { terminalPrint("Not found"); return; }
    if (f.size() > 8192) { f.close(); terminalPrint("Script too large"); return; }
    int n = 0;
    while (f.available() && n < 96) {
      String line = f.readStringUntil('\n'); line.trim();
      terminalPrint(String(++n) + ": " + line);
    }
    f.close(); return;
  }
  if (action == "edit") { openEditor(path); return; }
  if (action == "run") {
    if (msRunning) { terminalPrint("Script already running. Use script stop"); return; }
    msLoad(name); return;
  }
  if (action == "delete" && space >= 0 && rest.substring(space + 1) == "yes") {
    if (msRunning && msActiveName == name) { terminalPrint("Stop this script first"); return; }
    terminalPrint(LittleFS.remove(path) ? "Script deleted" : "Not found"); return;
  }
  terminalPrint("Unknown syntax. Type: script help");
}

// ========================= EXTRA PRACTICAL COMMANDS =========================
void cmdExtraTools(String command) {
  String lower = command; lower.toLowerCase();
  if (lower == "wifi channel") {
    if (WiFi.status() == WL_CONNECTED) terminalPrint("WiFi channel: " + String(WiFi.channel()));
    else terminalPrint("WiFi disconnected");
  } else if (lower == "wifi gateway") {
    terminalPrint(WiFi.status() == WL_CONNECTED ? "Gateway: " + WiFi.gatewayIP().toString() : "WiFi disconnected");
  } else if (lower == "wifi subnet") {
    terminalPrint(WiFi.status() == WL_CONNECTED ? "Subnet: " + WiFi.subnetMask().toString() : "WiFi disconnected");
  } else if (lower == "wifi dns") {
    terminalPrint(WiFi.status() == WL_CONNECTED ? "DNS: " + WiFi.dnsIP().toString() : "WiFi disconnected");
  } else if (lower == "random" || lower.startsWith("random ")) {
    String args = command.length() <= 7 ? "" : command.substring(7); args.trim();
    int space = args.indexOf(' '); int32_t minV, maxV;
    if (space < 1 || !msValue(args.substring(0, space), minV) ||
        !msValue(args.substring(space + 1), maxV) || minV > maxV) {
      terminalPrint("Usage: random <min> <max>"); return;
    }
    terminalPrint("Random: " + String((int32_t)(minV + (int64_t)(esp_random() % ((uint64_t)maxV - minV + 1)))));
  } else if (lower == "uuid") {
    uint8_t bytes[16];
    for (int i = 0; i < 16; i += 4) { uint32_t r = esp_random(); memcpy(bytes + i, &r, 4); }
    bytes[6] = (bytes[6] & 0x0F) | 0x40; bytes[8] = (bytes[8] & 0x3F) | 0x80;
    char id[37];
    snprintf(id, sizeof(id), "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
      bytes[0],bytes[1],bytes[2],bytes[3],bytes[4],bytes[5],bytes[6],bytes[7],
      bytes[8],bytes[9],bytes[10],bytes[11],bytes[12],bytes[13],bytes[14],bytes[15]);
    terminalPrint(id);
  } else if (lower == "password" || lower.startsWith("password ")) {
    String lengthText = lower.length() > 9 ? lower.substring(9) : "16"; lengthText.trim();
    int32_t count = 0;
    if (!msValue(lengthText, count) || count < 8 || count > 64) { terminalPrint("Usage: password <8..64>"); return; }
    const char chars[] = "ABCDEFGHJKLMNPQRSTUVWXYZabcdefghijkmnopqrstuvwxyz23456789!@#%+-_";
    String password; password.reserve(count);
    for (int i = 0; i < count; ++i) password += chars[esp_random() % (sizeof(chars) - 1)];
    terminalPrint("Generated: " + password);
    terminalPrint("Note: visible in terminal history");
  } else if (lower == "hex" || lower.startsWith("hex ") || lower == "binary" || lower.startsWith("binary ")) {
    bool binary = lower.startsWith("binary");
    String arg = command.substring(binary ? 6 : 3); arg.trim(); int32_t number;
    if (!msValue(arg, number)) { terminalPrint(binary ? "Usage: binary <integer>" : "Usage: hex <integer>"); return; }
    terminalPrint(String(number) + (binary ? " = 0b" : " = 0x") + String((uint32_t)number, binary ? BIN : HEX));
  } else if (lower == "diskcheck") {
    size_t total = LittleFS.totalBytes(), used = LittleFS.usedBytes();
    terminalPrint("LittleFS: " + String(used) + "/" + String(total) + " bytes");
    terminalPrint("Free: " + String(total >= used ? total - used : 0) + " bytes");
    terminalPrint("Scripts dir: " + String(LittleFS.exists("/scripts") ? "OK" : "not created"));
    terminalPrint("Notes: " + String(LittleFS.exists(NOTES_FILE) ? "present" : "none"));
    terminalPrint("Tasks: " + String(LittleFS.exists(TODO_FILE) ? "present" : "none"));
  }
}

// Editor state must be declared before executeCommand(), which references editorPath.
String editorPath = "";
String editorText = "";
int editorViewLine = 0;
bool editorDirty = false;

void executeCommand(String command) {
  command.trim();
  if (!command.length()) return;

  String lower = command;
  lower.toLowerCase();
  if (lower.startsWith("minios groq key ")) {
    terminalPrint("# minios groq key ********");
  } else if (lower.startsWith("minios openai key ") &&
             lower != "minios openai key status" && lower != "minios openai key clear") {
    terminalPrint("# minios openai key ********");
  } else if (lower.startsWith("wifi connect ")) {
    terminalPrint("# wifi connect ********");  // do not log WiFi passwords
  } else {
    terminalPrint("# " + command);
  }

  if (lower == "help" || lower == "?" || lower == "help quick") { printQuickHelp(""); return; }
  if (lower.startsWith("help ") && lower != "help all" && lower != "help full") {
    printQuickHelp(command.substring(5)); return;
  }
  if (lower == "help all" || lower == "help full") {
    terminalPrint("HELP - MiniOS command reference");
    terminalPrint("minios help : system information commands");
    terminalPrint("help/? : show this command list");
    terminalPrint("clear/cls : clear terminal history");
    terminalPrint("echo <text> : print text");
    terminalPrint("about : show MiniOS information");
    terminalPrint("reboot/restart : restart ESP32-C6");
    terminalPrint("brightness <0-100> : set display brightness");
    terminalPrint("sound <on|off|beep|status> : buzzer control");
    terminalPrint("audio/status : show audio support status");
    terminalPrint("wifi scan : scan nearby WiFi networks");
    terminalPrint("wifi status : show WiFi connection");
    terminalPrint("wifi ip : show local IP address");
    terminalPrint("wifi rssi : show WiFi signal strength");
    terminalPrint("wifi connect <ssid> <pass> : connect and save WiFi");
    terminalPrint("wifi saved : show saved WiFi name");
    terminalPrint("wifi forget : erase saved WiFi credentials");
    terminalPrint("wifi off/disconnect : disconnect WiFi");
    terminalPrint("wifi name : show connected SSID");
    terminalPrint("wifi hostname <name> : set WiFi hostname");
    terminalPrint("ping <website> : test website connection and response time");
    terminalPrint("website create [text] : create a web page on LittleFS");
    terminalPrint("website start : start HTTP website server");
    terminalPrint("website stop : stop HTTP website server");
    terminalPrint("website status : show web server status and URL");
    terminalPrint("website show : show current web page content");
    terminalPrint("website files : list website files and assets");
    terminalPrint("website asset <file> [name] : copy file into /website/assets");
    terminalPrint("website url : show website URL");
    terminalPrint("website files : list website files/assets");
    terminalPrint("website image <file> [name] : copy local image into website/assets");
    terminalPrint("website css <text> : create style.css");
    terminalPrint("website js <text> : create script.js");
    terminalPrint("bt scan : scan BLE keyboards");
    terminalPrint("bt devices : list BLE keyboards");
    terminalPrint("bt connect <n> : connect keyboard number n");
    terminalPrint("bt disconnect : disconnect BLE keyboard");
    terminalPrint("bt status : show keyboard status");
    terminalPrint("bt name : show MiniOS BLE name");
    terminalPrint("explorer : open graphical Windows-style file manager");
    terminalPrint("edit/notepad <file> : open text editor");
    terminalPrint("editor : open last/current editor file");
    terminalPrint("ls/dir [path] : list files and folders");
    terminalPrint("pwd : show current filesystem path");
    terminalPrint("cd <dir> : change current directory (cd / or cd home = root)");
    terminalPrint("cd .. : go to parent directory");
    terminalPrint("paths may use / or relative names, e.g. read packages/pkgtest.txt");
    terminalPrint("unique prefixes work when unambiguous, e.g. read pk");
    terminalPrint("paths: /absolute, relative, . and .. supported");
    terminalPrint("unique prefixes work: read pk -> /pkgtest.txt if unique");
    terminalPrint("tab-friendly paths: cd packages, then ls and read file");
    terminalPrint("tree [path] : show folder tree");
    terminalPrint("cat/type <file> : display a text file");
    terminalPrint("touch <file> : create an empty file");
    terminalPrint("write <file> <text> : create/overwrite file");
    terminalPrint("append <file> <text> : append text to file");
    terminalPrint("mkdir <dir> : create a directory");
    terminalPrint("rmdir <dir> : remove an empty directory");
    terminalPrint("rm/del <file> : remove a file");
    terminalPrint("rename <old> <new> : rename a file/folder");
    terminalPrint("cp <src> <dst> : copy a file");
    terminalPrint("df/fsinfo : show LittleFS storage usage");
    terminalPrint("pkg help : show MiniBrew package commands");
    terminalPrint("pkg update : download package index");
    terminalPrint("pkg search <term> : search package index");
    terminalPrint("pkg install <name> | owner/repo [file]");
    terminalPrint("GitHub file types: txt/html/css/js/png/jpg/etc. supported");
    terminalPrint("pkg remove <name> : remove installed package");
    terminalPrint("pkg list : list installed packages");
    terminalPrint("pkg info <name> : show package information");
    terminalPrint("pkg repo <url> : set package repository index");
    terminalPrint("pkg df : show package filesystem usage");
    terminalPrint("pkg run <name> : run a built-in package helper");
    terminalPrint("pkg doctor : check package manager files");
    terminalPrint("pkg clean : remove package temp files");
    terminalPrint("minibrew/brew/homebrew : aliases for pkg");
    terminalPrint("games/game : list available games");
    terminalPrint("pong : start Pong");
    terminalPrint("snake : start Snake");
    terminalPrint("tetris : start Tetris");
    terminalPrint("breakout : start Breakout");
    terminalPrint("invaders : start Space Invaders");
    terminalPrint("time : show uptime-based clock");
    terminalPrint("time sync : request NTP time sync");
    terminalPrint("hostname <name> : set system hostname");
    terminalPrint("ll [path] : long directory listing");
    terminalPrint("stat <file> : show file information");
    terminalPrint("du [path] : show directory size");
    terminalPrint("head <file> [n] : show first lines");
    terminalPrint("tail <file> [n] : show last lines");
    terminalPrint("wc <file> : count lines words bytes");
    terminalPrint("find <text> <file> : search inside a text file");
    terminalPrint("hash <file> : calculate FNV-1a hash");
    terminalPrint("mkdirp <path> : create parent directories");
    terminalPrint("repeat <n> <text> : repeat output");
    terminalPrint("calc <a><op><b> : simple calculator");
    terminalPrint("exists <file> : test whether a file exists");
    terminalPrint("size <file> : show file size");
    terminalPrint("read <file> : print raw file content");
    terminalPrint("examples: cd packages ; read pkgtest.txt ; cd home");
    terminalPrint("or: read /packages/pkgtest.txt ; read pk (unique prefix)");
    terminalPrint("upper <text> : convert text to uppercase");
    terminalPrint("lower <text> : convert text to lowercase");
    terminalPrint("reverse <text> : reverse text");
    terminalPrint("count <text> : count characters and words");
    terminalPrint("bar [n] : draw progress bar");
    terminalPrint("minios tasks : show FreeRTOS tasks");
    terminalPrint("minios webdev true|false : enable/disable WebDev (browser terminal, explorer and system info)");
    terminalPrint("minios openai key <KEY> : save OpenAI API key in NVS");
    terminalPrint("minios openai key status|clear");
    terminalPrint("script help : easy MiniScript syntax + old syntax");
    terminalPrint("script demo : create demo; script run demo");
    terminalPrint("script new/add/show/edit/list/delete");
    terminalPrint("script stop/status/vars : control program");
    terminalPrint("uuid | random <min> <max> | password [n]");
    terminalPrint("hex <int> | binary <int> | diskcheck");
    terminalPrint("wifi gateway | subnet | dns | channel");
    terminalPrint("chat <question> : talk to ChatGPT");
    terminalPrint("chat clear : forget previous exchange");
    terminalPrint("website ai <request> : edit website with ChatGPT");
    terminalPrint("back : leave terminal for main menu");
    return;
  }

  if (lower == "script" || lower.startsWith("script ") || lower == "ms" || lower.startsWith("ms ")) {
    int skip = lower.startsWith("ms") ? 2 : 6;
    cmdMiniScript(command.length() > (size_t)skip ? command.substring(skip) : ""); return;
  }
  if (lower == "uuid" || lower == "diskcheck" || lower == "random" || lower.startsWith("random ") ||
      lower == "password" || lower.startsWith("password ") || lower == "hex" || lower.startsWith("hex ") ||
      lower == "binary" || lower.startsWith("binary ") || lower == "wifi channel" ||
      lower == "wifi gateway" || lower == "wifi subnet" || lower == "wifi dns") {
    cmdExtraTools(command); return;
  }

  if (lower == "status" || lower == "sysinfo" || lower == "health") { cmdQuickStatus(); return; }
  if (lower == "free" || lower == "mem") { cmdFree(); return; }
  if (lower == "uptime") { printUptime(); return; }
  if (lower == "date") { cmdDateNow(); return; }
  if (lower == "clock") { cmdClock(); return; }
  if (lower == "netinfo" || lower == "wifi quality" || lower == "wifi mac" || lower.startsWith("dns ") || lower == "dns") { cmdNetworkTools(command); return; }
  if (lower == "notes" || lower.startsWith("notes ")) { cmdNotes(command.length() > 6 ? command.substring(6) : ""); return; }
  if (lower == "todo" || lower.startsWith("todo ")) { cmdTodo(command.length() > 5 ? command.substring(5) : ""); return; }
  if (lower == "timer" || lower.startsWith("timer ")) { cmdReminder(command.length() > 6 ? command.substring(6) : ""); return; }
  if (lower == "stopwatch" || lower.startsWith("stopwatch ")) { cmdStopwatch(command.length() > 10 ? command.substring(10) : ""); return; }

  if (lower == "clear" || lower == "cls") { terminalOutputCount = 0; terminalScroll = 0; return; }
  if (lower == "back") {
    terminalLine = "";
    terminalCharMode = false;
    screen = MAIN_MENU;
    menuIndex = 0;
    drawMain();
    return;
  }
  if (lower == "exit" || lower == "quit" || lower == "home") {
    terminalLine = "";
    terminalCharMode = false;
    screen = MAIN_MENU;
    menuIndex = 0;
    drawMain();
    return;
  }
  if (lower == "about") { terminalPrint(String("MiniOS ") + MINIOS_VERSION + " - ESP32-C6"); terminalPrint("240x280 ST7789V3"); return; }
  if (lower.startsWith("sound ")) { cmdSound(command.substring(6)); return; }

  if (lower == "ping") {
    terminalPrint("usage: ping <website>");
    terminalPrint("example: ping google.com");
    return;
  }
  if (lower.startsWith("ping ")) {
    cmdPing(command.substring(5));
    return;
  }

  if (lower == "website" || lower.startsWith("website ")) {
    cmdWebsite(command.substring(7));
    return;
  }

  if (lower == "chat" || lower.startsWith("chat ")) {
    cmdAIChat(command.length() > 5 ? command.substring(5) : "");
    return;
  }

  if (lower == "audio" || lower == "audio status" || lower == "bt headphones") {
    terminalPrint("ESP32-C6: BLE only");
    terminalPrint("Classic Bluetooth/A2DP unavailable");
    return;
  }

  if (lower == "wifi scan") {
    terminalPrint("scanning...");
    scanWiFi();
    terminalPrint(String(wifiCount) + " networks");
    for (int i = 0; i < wifiCount && i < 8; ++i) terminalPrint(String(i) + ": " + wifiNames[i]);
    return;
  }
  if (lower == "wifi status") {
    terminalPrint(WiFi.status() == WL_CONNECTED ? "connected" : "disconnected");
    if (WiFi.status() == WL_CONNECTED) terminalPrint(WiFi.SSID());
    return;
  }
  if (lower == "wifi ip") {
    terminalPrint(WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : "no IP");
    return;
  }
  if (lower == "wifi rssi") {
    terminalPrint(WiFi.status() == WL_CONNECTED ? String(WiFi.RSSI()) + " dBm" : "not connected");
    return;
  }
  if (lower == "wifi off" || lower == "wifi disconnect") { WiFi.disconnect(); terminalPrint("wifi disconnected"); return; }
  if (lower == "wifi name") { terminalPrint(WiFi.SSID()); return; }
  if (lower == "wifi saved") {
    String s = savedWiFiSSID();
    terminalPrint(s.length() ? ("saved SSID: " + s) : "no saved WiFi");
    return;
  }
  if (lower == "wifi forget") {
    clearSavedWiFi();
    WiFi.disconnect(true, true);
    terminalPrint("saved WiFi credentials erased");
    return;
  }
  if (lower.startsWith("wifi hostname ")) { String h = command.substring(14); h.trim(); WiFi.setHostname(h.c_str()); terminalPrint("hostname=" + h); return; }
  if (lower.startsWith("wifi connect ")) {
    String args = command.substring(13); args.trim();
    int sp = args.indexOf(' ');
    if (sp < 0) { terminalPrint("wifi connect <ssid> <password>"); return; }
    String ssid = args.substring(0, sp); String pass = args.substring(sp + 1); pass.trim();
    WiFi.begin(ssid.c_str(), pass.c_str());
    terminalPrint("connecting...");
    unsigned long start = millis();
    while (WiFi.status() != WL_CONNECTED && millis() - start < 15000UL) delay(100);
    if (WiFi.status() == WL_CONNECTED) {
      saveWiFiCredentials(ssid, pass);
      terminalPrint("connected and credentials saved");
    } else {
      terminalPrint("failed");
    }
    return;
  }

  if (lower == "bt scan") {
    terminalPrint("scanning BLE devices...");
    startBLEScan();
    terminalPrint(String(bleDeviceCount) + " BLE device(s) found");
    for (int i = 0; i < bleDeviceCount && i < 8; ++i) {
      terminalPrint(String(i) + ": " + bleDevices[i].name + (bleDevices[i].keyboardCandidate ? " [HID]" : ""));
    }
    return;
  }
  if (lower == "bt devices") {
    if (!bleDeviceCount) terminalPrint("no devices");
    for (int i = 0; i < bleDeviceCount; ++i) {
      terminalPrint(String(i) + ": " + bleDevices[i].name);
      terminalPrint(bleDevices[i].address.toString().c_str());
    }
    return;
  }
  if (lower.startsWith("bt connect ")) {
    int idx = command.substring(11).toInt();
    if (connectBLEKeyboard(idx)) terminalPrint("BLE keyboard connected");
    else terminalPrint("BLE keyboard connection failed: " + bleLastError);
    return;
  }
  if (lower == "bt disconnect") { disconnectBLEKeyboard(); terminalPrint("BLE disconnected"); return; }
  if (lower == "bt status") { terminalPrint(bleKeyboardConnected ? "BLE keyboard connected" : "BLE keyboard disconnected"); return; }
  if (lower == "bt name") { terminalPrint("MiniOS-C6"); return; }

  if (lower == "explorer" || lower == "filemanager" || lower == "files") { openExplorer(); return; }
  if (lower.startsWith("edit ")) { openEditor(command.substring(5)); return; }
  if (lower.startsWith("notepad ")) { openEditor(command.substring(8)); return; }
  if (lower == "editor") { if (editorPath.length()) openEditor(editorPath); else terminalPrint("editor: no file selected"); return; }
  if (lower == "ls" || lower == "dir") { cmdLs("."); return; }
  if (lower.startsWith("ls ")) { cmdLs(command.substring(3)); return; }
  if (lower.startsWith("cat ") || lower.startsWith("type ")) { cmdCat(lower.startsWith("cat ") ? command.substring(4) : command.substring(5)); return; }
  if (lower.startsWith("read ")) { cmdReadByte(command.substring(5)); return; }
  if (lower.startsWith("touch ")) { cmdTouch(command.substring(6)); return; }
  if (lower.startsWith("mkdir ")) { cmdMkdir(command.substring(6)); return; }
  if (lower.startsWith("rmdir ")) { cmdRmdir(command.substring(6)); return; }
  if (lower.startsWith("rm ") || lower.startsWith("del ")) { cmdRm(lower.startsWith("rm ") ? command.substring(3) : command.substring(4)); return; }
  if (lower == "df" || lower == "fsinfo") { cmdPkgDf(); return; }
  if (lower == "pwd") { cmdPwd(); return; }
  if (lower.startsWith("cd ")) { cmdCd(command.substring(3)); return; }
  if (lower == "tree") { cmdTree("."); return; }
  if (lower.startsWith("tree ")) { cmdTree(command.substring(5)); return; }
  if (lower.startsWith("write ")) { cmdWrite(command.substring(6), false); return; }
  if (lower.startsWith("append ")) { cmdWrite(command.substring(7), true); return; }
  if (lower.startsWith("rename ")) { cmdRename(command.substring(7)); return; }
  if (lower.startsWith("cp ")) { cmdCopy(command.substring(3)); return; }

  if (lower == "minios" || lower.startsWith("minios ")) { cmdMiniOS(command.substring(6)); return; }

  if (lower == "pkg" || lower.startsWith("pkg ")) { handlePkgCommand(command.substring(3)); return; }
  if (lower == "minibrew" || lower.startsWith("minibrew ")) { handlePkgCommand(command.substring(8)); return; }
  if (lower == "homebrew" || lower.startsWith("homebrew ")) { handlePkgCommand(command.substring(8)); return; }
  if (lower == "brew" || lower.startsWith("brew ")) { handlePkgCommand(command.substring(4)); return; }

  if (lower == "games" || lower == "game") { terminalPrint("pong snake tetris breakout invaders"); return; }
  if (lower == "pong") { screen = PONG_GAME; pongStart(); return; }
  if (lower == "snake") { screen = SNAKE_GAME; snakeStart(); return; }
  if (lower == "tetris") { screen = TETRIS_GAME; drawClassicGame("Tetris"); return; }
  if (lower == "breakout") { screen = BREAKOUT_GAME; drawClassicGame("Breakout"); return; }
  if (lower == "invaders") { screen = INVADERS_GAME; drawClassicGame("Invaders"); return; }

  if (lower == "time") { terminalPrint("uptime-based clock; no RTC configured"); printUptime(); return; }
  if (lower == "time sync") {
    configTzTime("CET-1CEST,M3.5.0/2,M10.5.0/3", "pool.ntp.org", "time.nist.gov");
    terminalPrint("NTP sync requested (Europe/Berlin)");
    return;
  }
  if (lower.startsWith("hostname ")) { String h = command.substring(9); h.trim(); WiFi.setHostname(h.c_str()); terminalPrint("hostname=" + h); return; }

  // Nothing matched: always report an unknown command instead of silently ignoring it.
  terminalPrint("Unknown command: " + command);
  terminalPrint("Type 'help' for available commands.");
  return;

}

void processBLEKeyboardInput() {
  if ((screen != TERMINAL && screen != EDITOR_SCREEN) || !bleKeyboardConnected || !bleKeyboardReady) return;
  char c;
  while (bleQueuePop(c)) {
    wakeDisplay();

    if (screen == EDITOR_SCREEN) {
      if (c == '\b') {
        editorBackspace();
      } else if (c == '\n' || c == '\r') {
        editorInsert('\n');
      } else if ((uint8_t)c >= 32) {
        editorInsert(c);
      }
      drawEditorContentArea();
      continue;
    }

    if (c == '\b') {
      if (terminalLine.length()) terminalLine.remove(terminalLine.length() - 1);
      terminalScroll = 0;
      drawTerminalInputLine();
      continue;
    }
    if (c == '\n') {
      if (terminalLine.length() < 2048) terminalLine += '\n';
      terminalScroll = 0;
      drawTerminalInputLine();
      continue;
    }
    if (c == '\r') {
      String cmd = terminalLine;
      terminalLine = "";
      terminalCharMode = false;
      terminalScroll = 0;
      executeCommand(cmd);
      if (screen == TERMINAL) drawTerminal();
      continue;
    }
    if (terminalLine.length() < 2048) terminalLine += c;
    drawTerminalInputLine();
  }
}

void handleTerminal() {
  // Any physical terminal interaction wakes the display.
  if (digitalRead(BTN_BT1) == LOW || digitalRead(BTN_LEFT) == LOW || digitalRead(BTN_UP) == LOW || digitalRead(BTN_DOWN) == LOW || digitalRead(BTN_OK) == LOW || digitalRead(BTN_RIGHT) == LOW) wakeDisplay();
  // BT1 = Backspace. With an empty line it leaves the terminal.
  if (btnBt1()) {
    if (terminalCharMode) {
      terminalCharMode = false;
      drawTerminalInputArea();
      return;
    }
    if (terminalLine.length()) {
      terminalLine.remove(terminalLine.length() - 1);
      drawTerminalInputLine();
      return;
    }
    screen = MAIN_MENU;
    menuIndex = 0;
    drawMain();
    return;
  }

  if (!terminalCharMode && btnLeft()) {
    terminalCharMode = true;
    drawTerminalInputArea();
    return;
  }

  if (terminalCharMode) {
    int count = strlen(terminalKeyboard);
    if (btnUp()) {
      --terminalCharIndex;
      if (terminalCharIndex < 0) terminalCharIndex = count - 1;
      drawTerminalInputArea();
    }
    if (btnDown()) {
      ++terminalCharIndex;
      if (terminalCharIndex >= count) terminalCharIndex = 0;
      drawTerminalInputArea();
    }
    if (btnRight() || btnOk()) {
      if (terminalLine.length() < 2048) terminalLine += terminalKeyboard[terminalCharIndex];
      terminalCharMode = false;
      drawTerminalInputArea();
    }
    return;
  }

  // Outside character selection UP/DOWN scroll the terminal history.
  if (btnUp()) {
    terminalScrollUp();
    drawTerminal();
    return;
  }
  if (btnDown()) {
    terminalScrollDown();
    drawTerminal();
    return;
  }

  if (btnOk()) {
    String cmd = terminalLine;
    terminalLine = "";
    terminalScroll = 0;
    executeCommand(cmd);
    if (screen == TERMINAL) drawTerminal();
  }
}


void drawAbout() {
  clearScreen(); title("About");
  tft.fillRoundRect(8, 44, 224, 179, 8, C_PANEL);
  tft.setTextSize(2); tft.setTextColor(C_ACCENT);
  tft.setCursor(17, 54); tft.print("MiniOS "); tft.print(MINIOS_VERSION);
  tft.setTextSize(1); tft.setTextColor(C_WHITE);
  tft.setCursor(17, 92);  tft.print("Board    ESP32-C6");
  tft.setCursor(17, 113); tft.print("Display  ST7789 240x280");
  tft.setCursor(17, 134); tft.print("Network  WiFi 2.4GHz + BLE");
  tft.setCursor(17, 155); tft.print("Free RAM "); tft.print(ESP.getFreeHeap() / 1024); tft.print(" KB");
  tft.setCursor(17, 176); tft.print("Storage  LittleFS");
  tft.setTextColor(C_MUTED);
  tft.setCursor(17, 198); tft.print("ChatGPT / Terminal / Tools");
  footer("LEFT/OK=Back");
}

// ========================= GAMES =========================
const char *gameItems[] = {"Pong", "Snake", "Classic Games"};
const char *classicItems[] = {"Tetris", "Breakout", "Invaders"};
const char *settingsItems[] = {"Display", "WiFi", "Bluetooth"};

void drawGames() {
  clearScreen(); title("Games");
  for (int i = 0; i < 3; ++i) item(42 + i * 46, gameItems[i], menuIndex == i);
  footer("LEFT=Back");
}

void drawClassic() {
  clearScreen(); title("Classic Games");
  for (int i = 0; i < 3; ++i) item(42 + i * 46, classicItems[i], menuIndex == i);
  footer("LEFT=Back");
}

void drawSettings() {
  clearScreen(); title("Settings");
  for (int i = 0; i < 3; ++i) item(42 + i * 44, settingsItems[i], menuIndex == i);
  footer("LEFT=Back");
}

void drawDisplay() {
  clearScreen(); title("Display");
  tft.setTextColor(C_WHITE); tft.setTextSize(2);
  tft.setCursor(12, 48); tft.print("Brightness");
  tft.setCursor(190, 48); tft.print(brightness); tft.print('%');
  tft.drawRoundRect(12, 88, 216, 22, 5, C_MUTED);
  int w = map(brightness, 0, 100, 0, 212);
  if (w > 0) tft.fillRoundRect(14, 90, w, 18, 3, C_ACCENT);
  footer("LEFT=Back UP/RIGHT+ DOWN-");
}

// ----- Snake -----
#define SNAKE_MAX 100
int snakeX[SNAKE_MAX], snakeY[SNAKE_MAX], snakeLen = 4, foodX = 10, foodY = 8, snakeDir = 1;
bool snakeRunning = false, snakeOver = false;
unsigned long snakeLast = 0;

void drawSnake() {
  clearScreen(); title("Snake");
  const int cell = 14;
  const int left = 0;
  const int top = 38;
  const int cols = 20;
  const int rows = 13;
  tft.drawRect(left, top, cols * cell, rows * cell + 2, C_WHITE);
  for (int i = 0; i < snakeLen; ++i) tft.fillRect(left + 1 + snakeX[i] * cell, top + 2 + snakeY[i] * cell, cell - 2, cell - 2, C_GREEN);
  tft.fillRect(left + 1 + foodX * cell, top + 2 + foodY * cell, cell - 2, cell - 2, C_RED);
  if (snakeOver) {
    tft.setTextColor(C_RED); tft.setTextSize(2); tft.setCursor(78, 110); tft.print("GAME OVER");
    tft.setTextColor(C_WHITE); tft.setTextSize(1); tft.setCursor(94, 132); tft.print("OK=Restart");
  }
}

void snakeStart() {
  snakeLen = 4;
  snakeX[0] = 10; snakeY[0] = 8;
  snakeX[1] = 9; snakeY[1] = 8;
  snakeX[2] = 8; snakeY[2] = 8;
  snakeX[3] = 7; snakeY[3] = 8;
  snakeDir = 1;
  foodX = random(1, 19); foodY = random(1, 13);
  snakeRunning = true; snakeOver = false; snakeLast = millis();
  drawSnake();
}

void snakeUpdate() {
  if (!snakeRunning || millis() - snakeLast < 150) return;
  snakeLast = millis();
  int nx = snakeX[0], ny = snakeY[0];
  if (snakeDir == 0) --ny; if (snakeDir == 1) ++nx; if (snakeDir == 2) ++ny; if (snakeDir == 3) --nx;
  if (nx < 0 || nx >= 20 || ny < 0 || ny >= 13) { snakeRunning = false; snakeOver = true; drawSnake(); return; }
  for (int i = 0; i < snakeLen; ++i) if (snakeX[i] == nx && snakeY[i] == ny) { snakeRunning = false; snakeOver = true; drawSnake(); return; }
  bool eat = (nx == foodX && ny == foodY);
  if (eat && snakeLen < SNAKE_MAX) ++snakeLen;
  for (int i = snakeLen - 1; i > 0; --i) { snakeX[i] = snakeX[i - 1]; snakeY[i] = snakeY[i - 1]; }
  snakeX[0] = nx; snakeY[0] = ny;
  if (eat) { foodX = random(1, 19); foodY = random(1, 13); }
  drawSnake();
}

// ----- Pong -----
int paddleY = 95, ballX = 140, ballY = 125, ballDX = -2, ballDY = 2;
bool pongRunning = false;
unsigned long pongLast = 0;

void drawPong() {
  clearScreen(); title("Pong");
  tft.drawRect(0, 38, 240, 164, C_WHITE);
  tft.fillRect(15, paddleY, 7, 42, C_WHITE);
  tft.fillCircle(ballX, ballY, 4, C_WHITE);
  if (!pongRunning) { tft.setTextSize(1); tft.setCursor(85, 110); tft.print("OK=Restart"); }
  footer("UP/DOWN=Move BT1=Home");
}

void pongStart() { paddleY = 120; ballX = 140; ballY = 140; ballDX = -2; ballDY = 2; pongRunning = true; pongLast = millis(); drawPong(); }

void pongUpdate() {
  if (!pongRunning || millis() - pongLast < 25) return;
  pongLast = millis(); ballX += ballDX; ballY += ballDY;
  if (ballY <= 42 || ballY >= 196) ballDY = -ballDY;
  if (ballX <= 25 && ballY >= paddleY && ballY <= paddleY + 42) ballDX = abs(ballDX);
  if (ballX >= 268) ballDX = -abs(ballDX);
  if (ballX < 0) { pongRunning = false; drawPong(); }
  else drawPong();
}

// ----- Classic game screens -----
void drawClassicGame(const char *name) {
  clearScreen(); title(name);
  tft.setTextSize(2); tft.setTextColor(C_GREEN);
  tft.setCursor(40, 90); tft.print(name);
  tft.setTextSize(1); tft.setTextColor(C_WHITE);
  tft.setCursor(20, 125); tft.print("Game placeholder in v8");
  tft.setCursor(20, 145); tft.print("Use BT1 to return");
  footer("BT1=Back");
}

void handleGames() {
  if (btnBt1()) {
    snakeRunning = false; pongRunning = false;
    screen = MAIN_MENU; menuIndex = 0; drawMain(); return;
  }
  if (screen == SNAKE_GAME) {
    if (btnUp() && snakeDir != 2) snakeDir = 0;
    if (btnDown() && snakeDir != 0) snakeDir = 2;
    if (btnLeft() && snakeDir != 1) snakeDir = 3;
    if (btnRight() && snakeDir != 3) snakeDir = 1;
    if (btnOk() && snakeOver) snakeStart();
    snakeUpdate();
  } else if (screen == PONG_GAME) {
    if (btnUp()) { paddleY -= 8; if (paddleY < 42) paddleY = 42; drawPong(); }
    if (btnDown()) { paddleY += 8; if (paddleY > 152) paddleY = 152; drawPong(); }
    if (btnOk() && !pongRunning) pongStart();
    pongUpdate();
  }
}

// ========================= FILE EXPLORER =========================
String explorerPath = "/";
int explorerIndex = 0;
int explorerCount = 0;
String explorerNames[24];
bool explorerIsDir[24];
size_t explorerSizes[24];

void explorerLoad() {
  explorerCount = 0;
  explorerIndex = constrain(explorerIndex, 0, 23);
  File dir = LittleFS.open(explorerPath, "r");
  if (!dir || !dir.isDirectory()) {
    if (dir) dir.close();
    explorerPath = "/";
    dir = LittleFS.open("/", "r");
  }
  if (!dir || !dir.isDirectory()) { if (dir) dir.close(); return; }
  File f = dir.openNextFile();
  while (f && explorerCount < 24) {
    String full = String(f.name());
    String name = full;
    int slash = name.lastIndexOf('/');
    if (slash >= 0) name = name.substring(slash + 1);
    if (name.length()) {
      explorerNames[explorerCount] = name;
      explorerIsDir[explorerCount] = f.isDirectory();
      explorerSizes[explorerCount] = f.isDirectory() ? 0 : f.size();
      ++explorerCount;
    }
    f.close();
    f = dir.openNextFile();
  }
  dir.close();
  if (explorerCount == 0) explorerIndex = 0;
  else if (explorerIndex >= explorerCount) explorerIndex = explorerCount - 1;
}

String explorerFullPath(int idx) {
  if (idx < 0 || idx >= explorerCount) return explorerPath;
  if (explorerPath == "/") return "/" + explorerNames[idx];
  return explorerPath + "/" + explorerNames[idx];
}

void explorerParent() {
  if (explorerPath == "/") return;
  int slash = explorerPath.lastIndexOf('/');
  if (slash <= 0) explorerPath = "/";
  else explorerPath = explorerPath.substring(0, slash);
  explorerIndex = 0;
  explorerLoad();
}

void drawFolderIcon(int x, int y, bool selected) {
  uint16_t c = selected ? C_YELLOW : C_FOLDER;
  tft.fillRect(x, y + 4, 16, 11, c);
  tft.fillRect(x + 2, y + 1, 7, 5, c);
  tft.drawRect(x, y + 4, 16, 11, C_DARKGREY);
}

void drawFileIcon(int x, int y, bool selected) {
  uint16_t c = selected ? C_WHITE : C_WINLIGHT;
  tft.fillRect(x + 2, y, 12, 16, c);
  tft.drawRect(x + 2, y, 12, 16, C_DARKGREY);
  tft.drawLine(x + 5, y + 6, x + 12, y + 6, C_DARKGREY);
  tft.drawLine(x + 5, y + 10, x + 12, y + 10, C_DARKGREY);
}

void drawExplorer() {
  explorerLoad();
  tft.fillScreen(C_WINBG);

  // Windows-like blue title bar.
  tft.fillRect(0, 0, 240, 32, C_WINBLUE);
  tft.setTextColor(C_WHITE);
  tft.setTextSize(2);
  tft.setCursor(8, 8);
  tft.print("File Explorer");

  // Address bar.
  tft.fillRoundRect(6, 38, 228, 25, 3, C_WHITE);
  tft.drawRoundRect(6, 38, 228, 25, 3, C_DARKGREY);
  tft.setTextColor(C_WINTEXT);
  tft.setTextSize(1);
  String shown = explorerPath;
  if (shown.length() > 34) shown = "..." + shown.substring(shown.length() - 31);
  tft.setCursor(13, 47);
  tft.print(shown);

  // Column labels.
  tft.setTextColor(C_DARKGREY);
  tft.setCursor(10, 70); tft.print("Name");
  tft.setCursor(190, 70); tft.print("Size");

  const int visible = 7;
  int first = (explorerIndex >= visible) ? explorerIndex - visible + 1 : 0;
  for (int row = 0; row < visible; ++row) {
    int i = first + row;
    if (i >= explorerCount) break;
    int y = 80 + row * 20;
    bool selected = (i == explorerIndex);
    if (selected) tft.fillRect(5, y - 2, 230, 19, C_WINBLUE);
    tft.setTextColor(selected ? C_WHITE : C_WINTEXT);
    if (explorerIsDir[i]) drawFolderIcon(9, y, selected);
    else drawFileIcon(9, y, selected);
    String n = explorerNames[i];
    if (n.length() > 25) n = n.substring(0, 24) + "~";
    tft.setCursor(31, y + 3);
    tft.print(n);
    if (!explorerIsDir[i]) {
      String sz = String((unsigned long)explorerSizes[i]);
      tft.setCursor(190, y + 3);
      tft.print(sz);
    } else {
      tft.setCursor(190, y + 3);
      tft.print("<DIR>");
    }
  }

  // Bottom status bar.
  tft.fillRect(0, 225, 240, 55, C_WINLIGHT);
  tft.setTextColor(C_WINTEXT);
  tft.setTextSize(1);
  tft.setCursor(8, 232);
  tft.print(explorerCount); tft.print(" items");
  tft.setCursor(8, 246);
  tft.print("UP/DOWN Select   OK Open");
  tft.setCursor(8, 260);
  tft.print("LEFT Parent      BT1 Back");
}

void openExplorer() {
  screen = EXPLORER_SCREEN;
  explorerPath = "/";
  explorerIndex = 0;
  drawExplorer();
}

void handleExplorer() {
  if (digitalRead(BTN_BT1) == LOW || digitalRead(BTN_LEFT) == LOW || digitalRead(BTN_UP) == LOW || digitalRead(BTN_DOWN) == LOW || digitalRead(BTN_OK) == LOW || digitalRead(BTN_RIGHT) == LOW) wakeDisplay();
  if (btnUp()) {
    if (explorerCount > 0) {
      --explorerIndex;
      if (explorerIndex < 0) explorerIndex = explorerCount - 1;
    }
    drawExplorer();
    return;
  }
  if (btnDown()) {
    if (explorerCount > 0) {
      ++explorerIndex;
      if (explorerIndex >= explorerCount) explorerIndex = 0;
    }
    drawExplorer();
    return;
  }
  if (btnLeft()) {
    explorerParent();
    drawExplorer();
    return;
  }
  if (btnBt1()) {
    screen = MAIN_MENU;
    menuIndex = 1;
    drawMain();
    return;
  }
  if (btnOk() || btnRight()) {
    if (explorerCount > 0 && explorerIsDir[explorerIndex]) {
      explorerPath = explorerFullPath(explorerIndex);
      explorerIndex = 0;
      drawExplorer();
    } else if (explorerCount > 0) {
      String path = explorerFullPath(explorerIndex);
      File f = LittleFS.open(path, "r");
      if (f && !f.isDirectory()) {
        f.close();
        openEditor(path);
      } else {
        if (f) f.close();
      }
    }
  }
}

// ========================= TEXT EDITOR =========================
String editorRenderedLines[21];
bool editorRenderCacheValid = false;

bool editorLooksText(const String &path) {
  String p = path; p.toLowerCase();
  return p.endsWith(".txt") || p.endsWith(".html") || p.endsWith(".htm") ||
         p.endsWith(".css") || p.endsWith(".js") || p.endsWith(".json") ||
         p.endsWith(".xml") || p.endsWith(".md") || p.endsWith(".ini") ||
         p.endsWith(".cfg") || p.endsWith(".log") || p.endsWith(".csv") ||
         p.indexOf('.') < 0;
}

void editorLoadFile() {
  editorText = "";
  if (!editorPath.length()) return;
  File f = LittleFS.open(editorPath, "r");
  if (!f) return;
  while (f.available() && editorText.length() < EDITOR_MAX_BYTES) {
    editorText += (char)f.read();
  }
  f.close();
  editorDirty = false;
}

void editorSave() {
  if (!editorPath.length()) return;
  String path = resolvePathFlexible(editorPath);
  if (!path.startsWith("/")) path = "/" + path;
  int slash = path.lastIndexOf('/');
  if (slash > 0) {
    String parent = path.substring(0, slash);
    if (!LittleFS.exists(parent)) {
      terminalPrint("editor: parent directory does not exist");
      return;
    }
  }
  File f = LittleFS.open(path, "w");
  if (!f) {
    terminalPrint("editor: save failed");
    return;
  }
  f.print(editorText);
  f.close();
  editorPath = path;
  editorDirty = false;
}

void editorInsert(char c) {
  if (editorText.length() >= EDITOR_MAX_BYTES) return;
  editorText += c;
  editorDirty = true;
}

void editorBackspace() {
  if (!editorText.length()) return;
  editorText.remove(editorText.length() - 1);
  editorDirty = true;
}

void openEditor(const String &pathArg) {
  String path = pathArg;
  path.trim();
  if (!path.length()) {
    terminalPrint("edit <file>");
    return;
  }
  path = resolvePathFlexible(path);
  if (!path.startsWith("/")) path = "/" + path;
  editorPath = path;
  editorLoadFile();
  editorViewLine = 0;
  screen = EDITOR_SCREEN;
  drawEditor();
}

void drawEditorContentArea() {
  // Incremental/dirty-region renderer for the editor.
  // Typing normally changes only the final visible row, so only changed rows
  // are cleared and redrawn. No full 240x171 content-area erase is performed.
  tft.setTextWrap(false);
  tft.setTextSize(1);

  const int COLS = 39;
  const int ROWS = 21;
  String newLines[ROWS];
  for (int r = 0; r < ROWS; ++r) newLines[r] = String();

  int targetStart = 0;
  int lineNo = 0;
  if (editorViewLine > 0) {
    for (int n = 0; n < (int)editorText.length() && lineNo < editorViewLine; ++n) {
      if (editorText[n] == '\n') {
        ++lineNo;
        targetStart = n + 1;
      }
    }
  }

  int shown = 0;
  int i = targetStart;
  while (i < (int)editorText.length() && shown < ROWS) {
    int end = i;
    while (end < (int)editorText.length() &&
           editorText[end] != '\n' && end - i < COLS) {
      ++end;
    }

    newLines[shown] = editorText.substring(i, end);
    ++shown;

    if (end < (int)editorText.length() && editorText[end] == '\n')
      i = end + 1;
    else
      i = end;
  }

  // At least one blank line must be represented so deleting the last
  // character visibly removes it.
  if (shown == 0) newLines[0] = String();

  for (int r = 0; r < ROWS; ++r) {
    if (!editorRenderCacheValid || newLines[r] != editorRenderedLines[r]) {
      const int y = 59 + r * 8;

      // Dirty region only: one text row (240x8), not the whole editor.
      tft.fillRect(0, y - 1, 240, 8, C_WHITE);
      tft.setCursor(2, y);
      tft.setTextColor(C_WINTEXT, C_WHITE);

      String padded = newLines[r];
      if (padded.length() > COLS) padded = padded.substring(0, COLS);
      while (padded.length() < COLS) padded += ' ';
      tft.print(padded);

      editorRenderedLines[r] = newLines[r];
    }
  }

  editorRenderCacheValid = true;

  // Dirty marker: update only the 26x22 marker region when necessary.
  tft.fillRect(214, 32, 26, 22, C_WINLIGHT);
  if (editorDirty) {
    tft.setTextColor(C_RED, C_WINLIGHT);
    tft.setTextSize(1);
    tft.setCursor(222, 39);
    tft.print('*');
  }

  // Update only the byte-count field. The command help remains static.
  tft.fillRect(0, 225, 115, 13, C_WINLIGHT);
  tft.setTextColor(C_WINTEXT, C_WINLIGHT);
  tft.setTextSize(1);
  tft.setCursor(6, 232);
  String sizeText = String((unsigned long)editorText.length()) + " bytes";
  tft.print(sizeText);

  // These are static and already rendered by drawEditor().
}

void drawEditor() {
  // Full render only when entering the editor or changing view state.
  editorRenderCacheValid = false;
  tft.fillScreen(C_WINBG);
  tft.fillRect(0, 0, 240, 32, C_WINBLUE);
  tft.setTextColor(C_WHITE);
  tft.setTextSize(2);
  tft.setCursor(7, 8);
  tft.print("MiniOS Editor");

  tft.fillRect(0, 32, 240, 22, C_WINLIGHT);
  tft.setTextSize(1);
  tft.setTextColor(C_WINTEXT);
  String name = editorPath;
  if (name.length() > 36) name = "..." + name.substring(name.length() - 33);
  tft.setCursor(6, 39);
  tft.print(name);
  if (editorDirty) {
    tft.setTextColor(C_RED);
    tft.setCursor(222, 39);
    tft.print('*');
  }

  drawEditorContentArea();
}

void handleEditor() {
  if (digitalRead(BTN_BT1) == LOW || digitalRead(BTN_LEFT) == LOW || digitalRead(BTN_UP) == LOW || digitalRead(BTN_DOWN) == LOW || digitalRead(BTN_OK) == LOW || digitalRead(BTN_RIGHT) == LOW) wakeDisplay();

  if (btnBt1()) {
    editorBackspace();
    drawEditorContentArea();
    return;
  }
  if (btnLeft()) {
    screen = EXPLORER_SCREEN;
    drawExplorer();
    return;
  }
  if (btnUp()) {
    if (editorViewLine > 0) --editorViewLine;
    drawEditor();
    return;
  }
  if (btnDown()) {
    ++editorViewLine;
    drawEditor();
    return;
  }
  if (btnOk()) {
    editorSave();
    drawEditor();
    return;
  }
}

// ========================= NAVIGATION =========================
void openTerminal() {
  screen = TERMINAL;
  terminalOutputCount = 0;
  terminalLine = "";
  terminalCharMode = false;
  terminalPrint("MiniOS Terminal");
  terminalPrint("type help");
  drawTerminal();
}

void handleNavigation() {
  if (screen == MAIN_MENU) {
    if (btnUp()) { if (--menuIndex < 0) menuIndex = 4; drawMain(); }
    if (btnDown()) { if (++menuIndex > 4) menuIndex = 0; drawMain(); }
    if (btnOk() || btnRight()) {
      if (menuIndex == 0) openTerminal();
      else if (menuIndex == 1) openExplorer();
      else if (menuIndex == 2) { screen = GAMES_MENU; menuIndex = 0; drawGames(); }
      else if (menuIndex == 3) { screen = SETTINGS_MENU; menuIndex = 0; drawSettings(); }
      else { screen = ABOUT_SCREEN; drawAbout(); }
    }
  }
  else if (screen == EXPLORER_SCREEN) {
    handleExplorer();
  }
  else if (screen == EDITOR_SCREEN) {
    handleEditor();
  }
  else if (screen == GAMES_MENU) {
    if (btnUp()) { if (--menuIndex < 0) menuIndex = 2; drawGames(); }
    if (btnDown()) { if (++menuIndex > 2) menuIndex = 0; drawGames(); }
    if (btnLeft()) { screen = MAIN_MENU; menuIndex = 1; drawMain(); }
    if (btnOk() || btnRight()) {
      if (menuIndex == 0) { screen = PONG_GAME; pongStart(); }
      else if (menuIndex == 1) { screen = SNAKE_GAME; snakeStart(); }
      else { screen = CLASSIC_MENU; menuIndex = 0; drawClassic(); }
    }
  }
  else if (screen == CLASSIC_MENU) {
    if (btnUp()) { if (--menuIndex < 0) menuIndex = 2; drawClassic(); }
    if (btnDown()) { if (++menuIndex > 2) menuIndex = 0; drawClassic(); }
    if (btnLeft()) { screen = GAMES_MENU; menuIndex = 2; drawGames(); }
    if (btnOk() || btnRight()) {
      if (menuIndex == 0) { screen = TETRIS_GAME; drawClassicGame("Tetris"); }
      else if (menuIndex == 1) { screen = BREAKOUT_GAME; drawClassicGame("Breakout"); }
      else { screen = INVADERS_GAME; drawClassicGame("Invaders"); }
    }
  }
  else if (screen == SETTINGS_MENU) {
    if (btnUp()) { if (--menuIndex < 0) menuIndex = 2; drawSettings(); }
    if (btnDown()) { if (++menuIndex > 2) menuIndex = 0; drawSettings(); }
    if (btnLeft()) { screen = MAIN_MENU; menuIndex = 3; drawMain(); }
    if (btnOk() || btnRight()) {
      if (menuIndex == 0) { screen = DISPLAY_MENU; drawDisplay(); }
      else if (menuIndex == 1) { scanWiFi(); screen = WIFI_LIST; drawWiFiList(); }
      else { bleDeviceCount = 0; menuIndex = 0; screen = BT_MENU; drawBTMenu(); startBLEScan(); }
    }
  }
  else if (screen == DISPLAY_MENU) {
    if (btnLeft()) { screen = SETTINGS_MENU; menuIndex = 0; drawSettings(); }
    if (btnUp() || btnRight()) { setBrightness(brightness + 5); drawDisplay(); }
    if (btnDown()) { setBrightness(brightness - 5); drawDisplay(); }
  }
  else if (screen == WIFI_LIST) {
    if (btnLeft()) { screen = SETTINGS_MENU; menuIndex = 1; drawSettings(); return; }
    if (btnUp() && wifiCount > 0) { if (--wifiIndex < 0) wifiIndex = wifiCount - 1; drawWiFiList(); }
    if (btnDown() && wifiCount > 0) { if (++wifiIndex >= wifiCount) wifiIndex = 0; drawWiFiList(); }
    if (btnOk() || btnRight()) {
      if (wifiCount > 0) { wifiPassword = ""; terminalCharIndex = 0; screen = WIFI_PASSWORD; drawWiFiPassword(); }
    }
  }
  else if (screen == WIFI_PASSWORD) {
    const int cols = 10;
    const int count = strlen(terminalKeyboard);

    // UP/DOWN move vertically through the compact keyboard.
    // DOWN from the last keyboard row selects CONNECT.
    if (btnUp()) {
      if (terminalCharIndex == count) {
        terminalCharIndex = count - 1;
      } else if (terminalCharIndex - cols >= 0) {
        terminalCharIndex -= cols;
      }
      drawWiFiPassword();
    }

    if (btnDown()) {
      if (terminalCharIndex == count) {
        // Already on CONNECT.
      } else if (terminalCharIndex + cols < count) {
        terminalCharIndex += cols;
      } else {
        terminalCharIndex = count;
      }
      drawWiFiPassword();
    }

    if (btnLeft()) {
      if (terminalCharIndex == count) {
        terminalCharIndex = count - 1;
      } else {
        int rowStart = (terminalCharIndex / cols) * cols;
        int rowEnd = min(rowStart + cols - 1, count - 1);
        if (terminalCharIndex > rowStart) --terminalCharIndex;
        else terminalCharIndex = rowEnd;
      }
      drawWiFiPassword();
    }

    if (btnRight()) {
      if (terminalCharIndex == count) {
        // Stay on CONNECT.
      } else {
        int rowStart = (terminalCharIndex / cols) * cols;
        int rowEnd = min(rowStart + cols - 1, count - 1);
        if (terminalCharIndex < rowEnd) ++terminalCharIndex;
        else terminalCharIndex = rowStart;
      }
      drawWiFiPassword();
    }

    // OK = use selected character OR connect when CONNECT is selected.
    if (btnOk()) {
      if (terminalCharIndex == count) {
        connectSelectedWiFi();
      } else {
        if (wifiPassword.length() < 63) wifiPassword += terminalKeyboard[terminalCharIndex];
        drawWiFiPassword();
      }
    }

    // BT1 = leave password screen immediately. It is NOT backspace here.
    if (btnBt1()) {
      screen = WIFI_LIST;
      drawWiFiList();
    }
  }
  else if (screen == WIFI_STATUS) {
    if (btnLeft() || btnOk()) { screen = WIFI_LIST; drawWiFiList(); }
  }
  else if (screen == BT_MENU) {
    if (btnLeft()) { screen = SETTINGS_MENU; menuIndex = 2; drawSettings(); return; }
    if (btnUp() && bleDeviceCount > 0) { if (--menuIndex < 0) menuIndex = bleDeviceCount - 1; drawBTMenu(); }
    if (btnDown() && bleDeviceCount > 0) { if (++menuIndex >= bleDeviceCount) menuIndex = 0; drawBTMenu(); }
    if (btnBt1()) { disconnectBLEKeyboard(); drawBTMenu(); }
    if (btnOk() || btnRight()) {
      if (bleDeviceCount == 0) { drawBTMenu(); startBLEScan(); }
      else {
        bool ok = connectBLEKeyboard(menuIndex);
        if (!ok) {
          terminalPrint("BLE keyboard connection failed: " + bleLastError);
          clearScreen();
          title("Bluetooth error");
          tft.setTextColor(C_RED);
          tft.setTextSize(1);
          tft.setCursor(8, 60);
          tft.print(bleLastError);
          footer("OK/LEFT=Back");
          delay(1200);
        }
        drawBTMenu();
      }
    }
  }
}

// ========================= SETUP / LOOP =========================
void setup() {
  // Do this before serial/WiFi/BLE initialization so the LCD backlight
  // is forced OFF as early as possible during every firmware start.
  pinMode(TFT_BL, OUTPUT);
  digitalWrite(TFT_BL, LOW);

  Serial.begin(115200);

  pinMode(BTN_UP, INPUT_PULLUP);
  pinMode(BTN_LEFT, INPUT_PULLUP);
  pinMode(BTN_RIGHT, INPUT_PULLUP);
  pinMode(BTN_DOWN, INPUT_PULLUP);
  pinMode(BTN_OK, INPUT_PULLUP);
  pinMode(BTN_BT1, INPUT_PULLUP);
#if BUZZER_PIN >= 0
  pinMode(BUZZER_PIN, OUTPUT);
#endif

  // Default user brightness. Keep the backlight OFF until the
  // ST7789 has finished its full reset/init sequence.
  brightness = 70;
  userBrightness = 70;
  lastActivityMs = millis();
  backlightPercent = 0;

  initDisplaySmooth();

  randomSeed(esp_random());

  if (!LittleFS.begin(true)) {
    Serial.println("LittleFS mount failed");
  } else {
    if (!LittleFS.exists(PKG_DIR)) LittleFS.mkdir(PKG_DIR);
    loadPackageConfig();
    ensurePackageIndex();
    websiteLoad();
  }

  initWiFiStorage();
  initGroqStorage();
  initOpenAIStorage();
  websiteAIDataMutex = xSemaphoreCreateMutex();
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.setSleep(true);
  startSavedWiFi();
  // First connection attempt happens immediately in startSavedWiFi().
  // Retries/scans begin 10 seconds later.
  lastWiFiReconnect = millis();
  lastAutoWiFiScan = millis();
  lastShownWiFiConnected = false;
  lastShownBLEConnected = false;

  Serial.println("[BLE] init...");
  NimBLEDevice::init("MiniOS-C6");
  NimBLEDevice::setPower(0);
  NimBLEDevice::setSecurityAuth(true, false, true);
  NimBLEDevice::setSecurityIOCap(BLE_HS_IO_NO_INPUT_OUTPUT);
  Serial.println("[BLE] ready");

  tft.setTextColor(C_WHITE);
  tft.setTextSize(3);
  tft.setCursor(78, 90);
  tft.print("MiniOS");
  tft.setTextSize(1);
  tft.setCursor(115, 125);
  tft.print("ESP32-C6");

  // Fade the backlight in after the display controller is fully ready.
  fadeBacklightTo(userBrightness, 320);
  delay(380);
  drawMain();
}

void loop() {
  if (websiteServerRunning) websiteServer.handleClient();

  // Any physical button wakes the display before power-saving is evaluated.
  // This prevents a dimmed/blank TFT from staying black when the user
  // starts a WiFi connection or navigates after being idle.
  if (digitalRead(BTN_BT1) == LOW || digitalRead(BTN_LEFT) == LOW ||
      digitalRead(BTN_UP) == LOW || digitalRead(BTN_DOWN) == LOW ||
      digitalRead(BTN_OK) == LOW || digitalRead(BTN_RIGHT) == LOW) {
    wakeDisplay();
  }

  updatePowerSaving();
  updateReminder();
  updateMiniScript();
  pollAutoWiFiScan();
  processBLEKeyboardInput();

  // Update connectivity graphics only when the connection state changes.
  // This prevents the ST7789 from being repainted 10 times per second.
  updateConnectivityUI();
  drawConnectionPopup();

  if (screen == WEBSITE_AI_LOADING) {
    updateWebsiteAI();
  } else if (screen == TERMINAL) {
    handleTerminal();
  } else if (screen == EDITOR_SCREEN) {
    handleEditor();
  } else if (screen == SNAKE_GAME || screen == PONG_GAME) {
    handleGames();
  } else {
    handleNavigation();
  }

  delay(5);
}
