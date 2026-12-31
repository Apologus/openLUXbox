// ============================================================================
// oLb_collection.ino - openLUXbox All-Games Collection
// Board: "NodeMCU 1.0 (ESP-12E Module)"
// ============================================================================
// Alle ausgewaehlten Spiele wurden aus ihren Originalquellen in getrennte
// Namespaces zusammengefuehrt. Gemeinsam genutzt werden:
//   - ein Framebuffer CRGB leds[256]
//   - ein FastLED-Controller (WS2812B, D4, GRB)
//   - olb_xy() gemaeß TSD-Serpentinenmapping
//   - die zentrale Vier-Tasten-Rueckkehr ins Menue
//   - das einmalige Startintro aus olb_init_v1.h
// ============================================================================

#include <Arduino.h>
#include <FastLED.h>
#include <ESP8266WiFi.h>
#include <math.h>
#include <string.h>
#include <ctype.h>
#include "olb_init_v1.h"

// ----------------------------------------------------------------------------
// Globale Hardware- und Menuekonstanten
// ----------------------------------------------------------------------------
static const uint8_t  OLB_MATRIX_W        = 16;
static const uint8_t  OLB_MATRIX_H        = 16;
static const uint16_t OLB_NUM_LEDS        = 256;
static const uint8_t  OLB_LED_PIN         = D4;
static const uint8_t  OLB_MENU_BRIGHTNESS = 51;   // ca. 20 % laut TSD

static const uint8_t OLB_BTN_LEFT_PIN  = D5;  // gelb, links
static const uint8_t OLB_BTN_RIGHT_PIN = D2;  // gruen, rechts
static const uint8_t OLB_BTN_DOWN_PIN  = D1;  // weiss, unten
static const uint8_t OLB_BTN_UP_PIN    = D6;  // blau, oben

static const uint8_t  OLB_BTN_COUNT        = 4;
static const uint8_t  OLB_BTN_PINS[OLB_BTN_COUNT] = {
  OLB_BTN_LEFT_PIN, OLB_BTN_RIGHT_PIN, OLB_BTN_DOWN_PIN, OLB_BTN_UP_PIN
};
static const uint32_t OLB_DEBOUNCE_MS      = 30UL;
static const uint32_t OLB_RETURN_HOLD_MS   = 4000UL;

// ----------------------------------------------------------------------------
// Globale Framebuffer- und Zustandsvariablen
// ----------------------------------------------------------------------------
CRGB leds[OLB_NUM_LEDS];

enum OlbAppState : uint8_t {
  OLB_APP_MENU = 0,
  OLB_APP_GAME = 1
};

static OlbAppState olb_appState = OLB_APP_MENU;
static uint8_t olb_selectedGame = 0;

// ----------------------------------------------------------------------------
// Prototypen globaler Funktionen
// ----------------------------------------------------------------------------
uint16_t olb_xy(uint8_t x, uint8_t y);
void olb_initReturnState();
void olb_updateReturnState();
bool olb_checkReturn();
bool olb_returnRequested();
bool olb_waitMs(uint32_t ms);

void setup();
void loop();

// ============================================================================
// Gemeinsames TSD-Serpentinenmapping
// ============================================================================
uint16_t olb_xy(uint8_t x, uint8_t y) {
  if ((y & 1U) == 0U) {
    return (uint16_t)y * OLB_MATRIX_W + (OLB_MATRIX_W - 1U - x);
  }
  return (uint16_t)y * OLB_MATRIX_W + x;
}

// ============================================================================
// Zentrale Vier-Tasten-Rueckkehr (30 ms Entprellung, 4 s ununterbrochen)
// ============================================================================
static bool     olb_retRaw[OLB_BTN_COUNT]     = { false, false, false, false };
static bool     olb_retStable[OLB_BTN_COUNT]  = { false, false, false, false };
static uint32_t olb_retChangedAt[OLB_BTN_COUNT] = { 0, 0, 0, 0 };
static bool     olb_retTracking = false;
static bool     olb_retLatched  = false;
static uint32_t olb_retHoldStart = 0;

void olb_initReturnState() {
  uint32_t now = millis();
  for (uint8_t i = 0; i < OLB_BTN_COUNT; ++i) {
    olb_retRaw[i]     = (digitalRead(OLB_BTN_PINS[i]) == LOW);
    olb_retStable[i]  = olb_retRaw[i];
    olb_retChangedAt[i] = now;
  }
  olb_retTracking = false;
  olb_retLatched  = false;
  olb_retHoldStart = 0;
}

void olb_updateReturnState() {
  uint32_t now = millis();
  bool anyRawReleased = false;
  bool allStableLow = true;

  for (uint8_t i = 0; i < OLB_BTN_COUNT; ++i) {
    bool reading = (digitalRead(OLB_BTN_PINS[i]) == LOW);
    if (reading != olb_retRaw[i]) {
      olb_retRaw[i] = reading;
      olb_retChangedAt[i] = now;
    }
    if (olb_retRaw[i] != olb_retStable[i] &&
        (uint32_t)(now - olb_retChangedAt[i]) >= OLB_DEBOUNCE_MS) {
      olb_retStable[i] = olb_retRaw[i];
    }
    if (!olb_retRaw[i]) anyRawReleased = true;
    if (!olb_retStable[i]) allStableLow = false;
  }

  if (anyRawReleased || !allStableLow) {
    olb_retTracking = false;
    olb_retLatched  = false;
    olb_retHoldStart = 0;
    return;
  }

  if (!olb_retTracking) {
    olb_retTracking = true;
    olb_retHoldStart = now;
    return;
  }

  if (!olb_retLatched &&
      (uint32_t)(now - olb_retHoldStart) >= OLB_RETURN_HOLD_MS) {
    olb_retLatched = true;
  }
}

bool olb_checkReturn() {
  olb_updateReturnState();
  return olb_retLatched;
}

bool olb_returnRequested() {
  return olb_retLatched;
}

// Blockierende Wartezeit, die Entprellung/Rueckkehr prueft und yield nutzt.
bool olb_waitMs(uint32_t ms) {
  uint32_t start = millis();
  do {
    olb_updateReturnState();
    if (olb_retLatched) return false;
    yield();
    ESP.wdtFeed();
    delay(1);
  } while ((uint32_t)(millis() - start) < ms);
  olb_updateReturnState();
  return !olb_retLatched;
}

// ============================================================================
// 4Pong - namespace game_4Pong
// ============================================================================
namespace game_4Pong {

// NodeMCU 1.0 (ESP-12E Module)
// Name: 4 Pong


// ============================================================
// DEFINES / PARAMETER
// ============================================================
static const auto LED_PIN = D4;
static const auto NUM_LEDS = 256;
static const auto MATRIX_W = 16;
static const auto MATRIX_H = 16;
static const auto BRIGHTNESS = 51;

static const auto BTN_LEFT = D5;
static const auto BTN_RIGHT = D2;
static const auto BTN_DOWN = 5;
static const auto BTN_UP = 12;

static const auto FPS = 30;
static const auto FRAME_MS = (1000 / FPS);

static const auto BALL_START_SPEED = 4.0f;
static const auto BALL_SPEED_INC = 1.0f;
static const auto BALL_SPEED_INTERVAL = 10000;

static const auto PADDLE_SIZE = 4;
static const auto PADDLE_DEFLECT_ANGLE = 10.0f;

static const auto GAMEOVER_SPEED = 12.0f;

static const auto DEBOUNCE_MS = 30;

// Farben
static const CRGB COL_BLACK = CRGB(0,0,0);
static const CRGB COL_BALL = CRGB(180,0,255);
static const CRGB COL_YELLOW = CRGB(255,255,80);
static const CRGB COL_GREEN = CRGB(80,255,80);
static const CRGB COL_BLUE = CRGB(80,160,255);
static const CRGB COL_WHITE = CRGB(255,255,255);
static const CRGB COL_CYAN = CRGB(80,255,255);
static const CRGB COL_MAGENTA = CRGB(255,80,255);

// ============================================================
// STARTBILDSCHIRM - FEST INTEGRIERTER HEXCODE
// ============================================================
const uint32_t PROGMEM SCREEN_START[16][16] = {
    {0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x50FF50, 0x000000, 0x000000},
    {0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x73FF50, 0x73FF50, 0x000000, 0x000000},
    {0x000000, 0x96FF50, 0x96FF50, 0x96FF50, 0x96FF50, 0x96FF50, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x96FF50, 0x000000, 0x96FF50, 0x000000, 0x000000},
    {0x000000, 0xB9FF50, 0x000000, 0x000000, 0x000000, 0xB9FF50, 0xB9FF50, 0x000000, 0x000000, 0x000000, 0xB9FF50, 0x000000, 0x000000, 0xB9FF50, 0x000000, 0x000000},
    {0x000000, 0xDCFF50, 0x000000, 0x000000, 0x000000, 0x000000, 0xDCFF50, 0x000000, 0x000000, 0xDCFF50, 0x000000, 0x000000, 0x000000, 0xDCFF50, 0x000000, 0x000000},
    {0x000000, 0xFFFF50, 0x000000, 0x000000, 0x000000, 0x000000, 0xFFFF50, 0x000000, 0x000000, 0xFFFF50, 0xFFFF50, 0xFFFF50, 0xFFFF50, 0xFFFF50, 0xFFFF50, 0x000000},
    {0x000000, 0xECED73, 0x000000, 0x000000, 0x000000, 0xECED73, 0xECED73, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0xECED73, 0x000000, 0x000000},
    {0x000000, 0xD9DC96, 0xD9DC96, 0xD9DC96, 0xD9DC96, 0xD9DC96, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0xD9DC96, 0x000000, 0x000000},
    {0x000000, 0xC6CAB9, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000},
    {0x000000, 0xB3B8DC, 0x000000, 0x000000, 0xB3B8DC, 0xB3B8DC, 0x000000, 0x000000, 0xB3B8DC, 0xB3B8DC, 0xB3B8DC, 0x000000, 0x000000, 0xB3B8DC, 0xB3B8DC, 0xB3B8DC},
    {0x000000, 0xA0A0FF, 0x000000, 0xA0A0FF, 0x000000, 0x000000, 0xA0A0FF, 0x000000, 0xA0A0FF, 0x000000, 0xA0A0FF, 0x000000, 0xA0A0FF, 0x000000, 0x000000, 0xA0A0FF},
    {0x000000, 0xB3B3FF, 0x000000, 0xB3B3FF, 0x000000, 0x000000, 0xB3B3FF, 0x000000, 0xB3B3FF, 0x000000, 0xB3B3FF, 0x000000, 0xB3B3FF, 0x000000, 0x000000, 0xB3B3FF},
    {0x000000, 0x000000, 0x000000, 0x000000, 0xC6C6FF, 0xC6C6FF, 0x000000, 0x000000, 0xC6C6FF, 0x000000, 0xC6C6FF, 0x000000, 0x000000, 0xC6C6FF, 0xC6C6FF, 0xC6C6FF},
    {0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0xD9D9FF},
    {0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0xECECFF, 0xECECFF, 0x000000},
    {0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000, 0x000000}
};

// ============================================================
// STRUCTS
// ============================================================
struct Button {
  uint8_t pin;
  bool lastState;
  bool pressed;
  unsigned long lastDebounce;
};
struct Paddle {
  int pos;
  int minPos;
  int maxPos;
};

// ============================================================
// PROTOTYPEN
// ============================================================
void clearMatrix();
void showStartScreen();
void startGame();
void updateButtons();
bool anyButtonPressed();
void handleInput();
void updateBall(unsigned long delta_ms);
void drawPaddles();
void drawBall();
bool isOnPaddle(int x, int y, int &paddleId, int &half);
void reflectBall(int paddleId, int half);
void drawGameOverScore();
CRGB getGradientColor(int y);

// ============================================================
// GLOBALE VARIABLEN
// ============================================================

Button btnLeft  = {BTN_LEFT,  HIGH, false, 0};
Button btnRight = {BTN_RIGHT, HIGH, false, 0};
Button btnDown  = {BTN_DOWN,  HIGH, false, 0};
Button btnUp    = {BTN_UP,    HIGH, false, 0};
Button* buttons[4] = {&btnLeft, &btnRight, &btnDown, &btnUp};

Paddle paddles[4];

float ballX, ballY;
float ballAngle;
float ballSpeed;

unsigned long lastSpeedUp;
int score;
unsigned long gameStartTime;

enum GameState { STATE_START, STATE_PLAY, STATE_GAMEOVER };
GameState gameState;

int   gameOverPixels;
float gameOverAccum;
CRGB  gameOverColor;
int   gameOverRound;
bool  gameOverScreenCleared;

unsigned long lastFrameTime;

// Verhindert sofortigen Start nach Boot
bool startScreenJustShown = false;

// 4x7 Ziffern Font (0-9)
const uint8_t FONT_4x7[10][7] PROGMEM = {
  {0b1110, 0b1001, 0b1001, 0b1001, 0b1001, 0b1001, 0b1110}, // 0
  {0b0100, 0b1100, 0b0100, 0b0100, 0b0100, 0b0100, 0b1110}, // 1
  {0b1110, 0b0001, 0b0001, 0b1110, 0b1000, 0b1000, 0b1111}, // 2
  {0b1110, 0b0001, 0b0001, 0b0110, 0b0001, 0b0001, 0b1110}, // 3
  {0b1001, 0b1001, 0b1001, 0b1111, 0b0001, 0b0001, 0b0001}, // 4
  {0b1111, 0b1000, 0b1000, 0b1110, 0b0001, 0b0001, 0b1110}, // 5
  {0b0110, 0b1000, 0b1000, 0b1110, 0b1001, 0b1001, 0b0110}, // 6
  {0b1111, 0b0001, 0b0010, 0b0100, 0b0100, 0b0100, 0b0100}, // 7
  {0b0110, 0b1001, 0b1001, 0b0110, 0b1001, 0b1001, 0b0110}, // 8
  {0b0110, 0b1001, 0b1001, 0b0111, 0b0001, 0b0001, 0b0110}  // 9
};

// 3x5 Font für "Sek." (S, e, k, .)
const uint8_t FONT_SEK[4][5] PROGMEM = {
  {0b111, 0b100, 0b111, 0b001, 0b111}, // S
  {0b111, 0b101, 0b111, 0b100, 0b111}, // e
  {0b101, 0b110, 0b100, 0b110, 0b101}, // k
  {0b000, 0b000, 0b000, 0b000, 0b010}  // .
};

// ============================================================
// SETUP
// ============================================================
void setupGame() {
  Serial.println("[4Pong] Setup gestartet");
  FastLED.setBrightness(BRIGHTNESS);

  uint32_t seed = 0;
  for (int i = 0; i < 32; i++) {
    seed ^= (uint32_t)analogRead(A0) << (i % 16);
    if (!olb_waitMs(1)) return;
  }
  for (int i = 0; i < 16; i++) {
    seed ^= (uint32_t)digitalRead(D3) << i;
  }
  randomSeed(seed);

  // Spielzustand vollständig zurücksetzen
  ballX = 7.5f; ballY = 7.5f;
  ballSpeed = BALL_START_SPEED;
  ballAngle = 45.0f;
  score = 0;
  gameOverPixels = 0;
  gameOverAccum = 0;
  gameOverColor = COL_BALL;
  gameOverRound = 0;
  gameOverScreenCleared = false;
  for (int i = 0; i < 4; i++) {
    buttons[i]->lastState = digitalRead(buttons[i]->pin);
    buttons[i]->pressed = false;
    buttons[i]->lastDebounce = millis();
  }

  clearMatrix();
  FastLED.show();
  if (!olb_waitMs(100)) return;
  showStartScreen();
  gameState = STATE_START;
  if (!olb_waitMs(300)) return;

  startScreenJustShown = true;
  lastFrameTime = millis();
  Serial.println("[4Pong] Warte auf Tastendruck...");
}

// ============================================================
// LOOP
// ============================================================
void loopGame() {
  if (olb_checkReturn()) return;
  yield(); // WDT-freundlich, kein wdtFeed nötig

  unsigned long now = millis();
  unsigned long delta = now - lastFrameTime;
  if (delta < FRAME_MS) return;
  lastFrameTime = now;

  updateButtons();

  switch (gameState) {

    case STATE_START:
      // Ersten Frame nach Boot überspringen
      if (startScreenJustShown) {
        startScreenJustShown = false;
        return;
      }
      if (anyButtonPressed()) {
        Serial.println("[4Pong] Startbildschirm: Taste gedrückt -> Spiel startet");
        startGame();
      }
      break;

    case STATE_PLAY:
      handleInput();
      updateBall(delta);
      if (gameState == STATE_PLAY) {
        clearMatrix();
        drawPaddles();
        drawBall();
        FastLED.show();
      }
      break;

    case STATE_GAMEOVER:
      if (!gameOverScreenCleared) {
        clearMatrix();
        FastLED.show();
        gameOverScreenCleared = true;
        lastSpeedUp = millis();  // Zeit speichern
        Serial.println("[GAMEOVER] Screen geleert, starte Score-Animation");
      } else if (millis() - lastSpeedUp > 4000) {  // 4 Sekunden warten
        if (anyButtonPressed()) {
          Serial.println("[GAMEOVER] Taste gedrückt -> Startbildschirm");
          showStartScreen();
          gameState = STATE_START;
          startScreenJustShown = true;
        } else {
          drawGameOverScore();
          FastLED.show();
        }
      } else {
        drawGameOverScore();
        FastLED.show();
      }
      break;
  }
}

// ============================================================
// HILFSFUNKTIONEN
// ============================================================
void clearMatrix() {
  fill_solid(leds, NUM_LEDS, COL_BLACK);
}

void showStartScreen() {
  Serial.println("[4Pong] Zeige integrierten Startbildschirm...");
  for (int y = 0; y < MATRIX_H; y++) {
    for (int x = 0; x < MATRIX_W; x++) {
      uint32_t color = pgm_read_dword(&SCREEN_START[y][x]);
      uint8_t r = (color >> 16) & 0xFF;
      uint8_t g = (color >> 8)  & 0xFF;
      uint8_t b =  color        & 0xFF;
      int idx = olb_xy(x, y);
      if (idx >= 0) leds[idx] = CRGB(r, g, b);
    }
  }
  FastLED.show();
  Serial.println("[4Pong] Startbildschirm angezeigt");
}

// ============================================================
// SPIEL INITIALISIEREN
// ============================================================
void startGame() {
  paddles[0].pos    = (MATRIX_W - PADDLE_SIZE) / 2;
  paddles[0].minPos = 0;
  paddles[0].maxPos = MATRIX_W - PADDLE_SIZE;

  paddles[1].pos    = (MATRIX_W - PADDLE_SIZE) / 2;
  paddles[1].minPos = 0;
  paddles[1].maxPos = MATRIX_W - PADDLE_SIZE;

  paddles[2].pos    = (MATRIX_H - PADDLE_SIZE) / 2;
  paddles[2].minPos = 0;
  paddles[2].maxPos = MATRIX_H - PADDLE_SIZE;

  paddles[3].pos    = (MATRIX_H - PADDLE_SIZE) / 2;
  paddles[3].minPos = 0;
  paddles[3].maxPos = MATRIX_H - PADDLE_SIZE;

  Serial.println("[4Pong] Schläger initialisiert (alle mittig)");

  ballX     = 7.5f;
  ballY     = 7.5f;
  ballSpeed = BALL_START_SPEED;
  lastSpeedUp = millis();
  gameStartTime = millis();
  score = 0;
  // Diagonaler Startwinkel, nie achsenparallel
  int baseAngles[] = {30, 60, 120, 150, 210, 240, 300, 330};
  ballAngle = baseAngles[random(0, 8)] + random(-10, 10);

  Serial.print("[4Pong] Ball startet: Winkel=");
  Serial.print(ballAngle);
  Serial.println(" Grad");

  gameOverPixels        = 0;
  gameOverAccum         = 0;
  gameOverColor         = COL_BALL;
  gameOverRound         = 0;
  gameOverScreenCleared = false;

  gameState = STATE_PLAY;
}

// ============================================================
// BUTTONS
// ============================================================
void updateButtons() {
  unsigned long now = millis();
  for (int i = 0; i < 4; i++) {
    Button* b = buttons[i];
    b->pressed = false;
    bool current = digitalRead(b->pin);
    if (current == LOW && b->lastState == HIGH) {
      if (now - b->lastDebounce > DEBOUNCE_MS) {
        b->pressed = true;
        b->lastDebounce = now;
        Serial.print("[BTN] Taste gedrückt: Index=");
        Serial.println(i);
      }
    }
    b->lastState = current;
  }
}

bool anyButtonPressed() {
  for (int i = 0; i < 4; i++) {
    if (buttons[i]->pressed) return true;
  }
  return false;
}

// ============================================================
// INPUT -> SCHLÄGER BEWEGEN
// ============================================================
void handleInput() {
  if (btnLeft.pressed) {
    if (paddles[0].pos > paddles[0].minPos) { paddles[0].pos--; Serial.println("[INPUT] Oben nach links"); }
    else Serial.println("[INPUT] Oben bereits am linken Rand");
    if (paddles[1].pos > paddles[1].minPos) { paddles[1].pos--; Serial.println("[INPUT] Unten nach links"); }
    else Serial.println("[INPUT] Unten bereits am linken Rand");
  }
  if (btnRight.pressed) {
    if (paddles[0].pos < paddles[0].maxPos) { paddles[0].pos++; Serial.println("[INPUT] Oben nach rechts"); }
    else Serial.println("[INPUT] Oben bereits am rechten Rand");
    if (paddles[1].pos < paddles[1].maxPos) { paddles[1].pos++; Serial.println("[INPUT] Unten nach rechts"); }
    else Serial.println("[INPUT] Unten bereits am rechten Rand");
  }
  if (btnUp.pressed) {
    if (paddles[2].pos > paddles[2].minPos) { paddles[2].pos--; Serial.println("[INPUT] Links nach oben"); }
    else Serial.println("[INPUT] Links bereits am oberen Rand");
    if (paddles[3].pos > paddles[3].minPos) { paddles[3].pos--; Serial.println("[INPUT] Rechts nach oben"); }
    else Serial.println("[INPUT] Rechts bereits am oberen Rand");
  }
  if (btnDown.pressed) {
    if (paddles[2].pos < paddles[2].maxPos) { paddles[2].pos++; Serial.println("[INPUT] Links nach unten"); }
    else Serial.println("[INPUT] Links bereits am unteren Rand");
    if (paddles[3].pos < paddles[3].maxPos) { paddles[3].pos++; Serial.println("[INPUT] Rechts nach unten"); }
    else Serial.println("[INPUT] Rechts bereits am unteren Rand");
  }
}

// ============================================================
// BALL UPDATE
// ============================================================
void updateBall(unsigned long delta_ms) {
  unsigned long now = millis();
  if (now - lastSpeedUp >= BALL_SPEED_INTERVAL) {
    ballSpeed += BALL_SPEED_INC;
    lastSpeedUp = now;
    Serial.print("[BALL] Geschwindigkeit erhöht auf ");
    Serial.println(ballSpeed);
  }

  float rad = ballAngle * PI / 180.0f;
  float dx = cos(rad) * ballSpeed * delta_ms / 1000.0f;
  float dy = sin(rad) * ballSpeed * delta_ms / 1000.0f;

  float newX = ballX + dx;
  float newY = ballY + dy;

  int nx = (int)round(newX);
  int ny = (int)round(newY);

  if (nx < 0 || nx >= MATRIX_W || ny < 0 || ny >= MATRIX_H) {
    score = (millis() - gameStartTime) / 1000;
    Serial.print("[BALL] Rand erreicht bei (");
    Serial.print(nx); Serial.print("/"); Serial.print(ny);
    Serial.print(") -> Game Over | Score: ");
    Serial.println(score);
    gameState             = STATE_GAMEOVER;
    gameOverPixels        = 0;
    gameOverAccum         = 0;
    gameOverColor         = COL_BALL;
    gameOverRound         = 0;
    gameOverScreenCleared = false;
    return;
  }

  int paddleId, half;
  if (isOnPaddle(nx, ny, paddleId, half)) {
    reflectBall(paddleId, half);
    float rad2 = ballAngle * PI / 180.0f;
    ballX = nx + cos(rad2);
    ballY = ny + sin(rad2);
    Serial.println("[BALL] Schläger getroffen!");
  } else {
    ballX = newX;
    ballY = newY;
  }
}

bool isOnPaddle(int x, int y, int &paddleId, int &half) {
  if (y == 0) {
    int p = paddles[0].pos;
    if (x >= p && x < p + PADDLE_SIZE) {
      paddleId = 0;
      half = (x < p + PADDLE_SIZE / 2) ? 0 : 1;
      return true;
    }
  }
  if (y == MATRIX_H - 1) {
    int p = paddles[1].pos;
    if (x >= p && x < p + PADDLE_SIZE) {
      paddleId = 1;
      half = (x < p + PADDLE_SIZE / 2) ? 0 : 1;
      return true;
    }
  }
  if (x == 0) {
    int p = paddles[2].pos;
    if (y >= p && y < p + PADDLE_SIZE) {
      paddleId = 2;
      half = (y < p + PADDLE_SIZE / 2) ? 0 : 1;
      return true;
    }
  }
  if (x == MATRIX_W - 1) {
    int p = paddles[3].pos;
    if (y >= p && y < p + PADDLE_SIZE) {
      paddleId = 3;
      half = (y < p + PADDLE_SIZE / 2) ? 0 : 1;
      return true;
    }
  }
  return false;
}

void reflectBall(int paddleId, int half) {
  float a = ballAngle;

  if (paddleId == 0 || paddleId == 1) {
    a = fmod(360.0f - a, 360.0f);
  } else {
    a = fmod(180.0f - a + 360.0f, 360.0f);
  }

  float deflect = 0;
  if (paddleId == 0 || paddleId == 1) {
    bool flyingLeft = (ballAngle > 90.0f && ballAngle < 270.0f);
    bool hitLeft    = (half == 0);
    deflect = (flyingLeft == hitLeft) ? PADDLE_DEFLECT_ANGLE : -PADDLE_DEFLECT_ANGLE;
  } else {
    bool flyingUp = (ballAngle > 180.0f && ballAngle < 360.0f);
    bool hitTop   = (half == 0);
    deflect = (flyingUp == hitTop) ? PADDLE_DEFLECT_ANGLE : -PADDLE_DEFLECT_ANGLE;
  }
  a = fmod(a + deflect + 360.0f, 360.0f);
  ballAngle = a;
}

// ============================================================
// ZEICHNEN
// ============================================================
void drawPaddles() {
  for (int i = 0; i < PADDLE_SIZE; i++) {
    int x = paddles[0].pos + i;
    CRGB col = (i < PADDLE_SIZE / 2) ? COL_GREEN : COL_YELLOW;
    int idx = olb_xy(x, 0);
    if (idx >= 0) leds[idx] = col;
  }
  for (int i = 0; i < PADDLE_SIZE; i++) {
    int x = paddles[1].pos + i;
    CRGB col = (i < PADDLE_SIZE / 2) ? COL_GREEN : COL_YELLOW;
    int idx = olb_xy(x, MATRIX_H - 1);
    if (idx >= 0) leds[idx] = col;
  }
  for (int i = 0; i < PADDLE_SIZE; i++) {
    int y = paddles[2].pos + i;
    CRGB col = (i < PADDLE_SIZE / 2) ? COL_BLUE : COL_WHITE;
    int idx = olb_xy(0, y);
    if (idx >= 0) leds[idx] = col;
  }
  for (int i = 0; i < PADDLE_SIZE; i++) {
    int y = paddles[3].pos + i;
    CRGB col = (i < PADDLE_SIZE / 2) ? COL_BLUE : COL_WHITE;
    int idx = olb_xy(MATRIX_W - 1, y);
    if (idx >= 0) leds[idx] = col;
  }

  // Ecken
  if (paddles[0].pos == 0 && paddles[2].pos == 0) {
    int idx = olb_xy(0, 0);
    if (idx >= 0) leds[idx] = COL_MAGENTA;
  }
  if ((paddles[0].pos + PADDLE_SIZE - 1 >= MATRIX_W - 1) && paddles[3].pos == 0) {
    int idx = olb_xy(MATRIX_W - 1, 0);
    if (idx >= 0) leds[idx] = COL_CYAN;
  }
  if (paddles[1].pos == 0 && (paddles[2].pos + PADDLE_SIZE - 1 >= MATRIX_H - 1)) {
    int idx = olb_xy(0, MATRIX_H - 1);
    if (idx >= 0) leds[idx] = CRGB(255, 255, 128);
  }
  if ((paddles[1].pos + PADDLE_SIZE - 1 >= MATRIX_W - 1) && (paddles[3].pos + PADDLE_SIZE - 1 >= MATRIX_H - 1)) {
    int idx = olb_xy(MATRIX_W - 1, MATRIX_H - 1);
    if (idx >= 0) leds[idx] = CRGB(128, 255, 128);
  }
}

void drawBall() {
  int bx = (int)round(ballX);
  int by = (int)round(ballY);
  int idx = olb_xy(bx, by);
  if (idx >= 0) leds[idx] = COL_BALL;
}

// ============================================================
// GAME OVER ANIMATION & SCORE ANZEIGE
// ============================================================
CRGB getGradientColor(int y) {
  // Verlauf der 4 Schlägerfarben von oben nach unten (y: 0 bis 15)
  // Grün -> Gelb -> Blau -> Weiß
  if (y <= 5) {
    fract8 f = (y * 255) / 5;
    return blend(COL_GREEN, COL_YELLOW, f);
  } else if (y <= 10) {
    fract8 f = ((y - 5) * 255) / 5;
    return blend(COL_YELLOW, COL_BLUE, f);
  } else {
    fract8 f = ((y - 10) * 255) / 5;
    return blend(COL_BLUE, COL_WHITE, f);
  }
}

void drawGameOverScore() {
  clearMatrix();

  char scoreStr[16];
  itoa(score, scoreStr, 10);
  int len = strlen(scoreStr);
  int totalWidth = len * 4 + (len - 1); // 4px Breite pro Ziffer + 1px Abstand

  int startX = 0;
  int startY = 1; // Ziffern oben (Y: 1 bis 7)

  if (totalWidth <= MATRIX_W) {
    startX = (MATRIX_W - totalWidth) / 2; // Horizontal zentriert
  } else {
    // Wenn Score breiter als 16 Pixel ist: sanftes horizontales Scrollen
    int scrollRange = totalWidth - MATRIX_W + 4;
    int scrollPos = (millis() / 250) % (scrollRange * 2);
    if (scrollPos >= scrollRange) {
      scrollPos = scrollRange * 2 - scrollPos;
    }
    startX = 2 - scrollPos;
  }

  // Ziffern zeichnen
  for (int i = 0; i < len; i++) {
    int digit = scoreStr[i] - '0';
    int curX = startX + i * 5;

    for (int row = 0; row < 7; row++) {
      uint8_t rowData = pgm_read_byte(&FONT_4x7[digit][row]);
      for (int col = 0; col < 4; col++) {
        if (rowData & (1 << (3 - col))) {
          // X-Achse gespiegelt korrigiert (Matrix X: MATRIX_W - 1 - px)
          int px = curX + col;
          int py = startY + row;
          if (px >= 0 && px < MATRIX_W && py >= 0 && py < MATRIX_H) {
            int idx = olb_xy(px, py);
            if (idx >= 0) leds[idx] = getGradientColor(py);
          }
        }
      }
    }
  }

  // "Sek." unten zeichnen (Y: 10 bis 14)
  int sekStartY = 10;
  int sekStartX = 1; // Startet bei X=1, passt perfekt für "Sek." (13px breit)
  for (int charIdx = 0; charIdx < 4; charIdx++) {
    int curX = sekStartX + charIdx * 4;
    for (int row = 0; row < 5; row++) {
      uint8_t rowData = pgm_read_byte(&FONT_SEK[charIdx][row]);
      for (int col = 0; col < 3; col++) {
        if (rowData & (1 << (2 - col))) {
          // X-Achse gespiegelt korrigiert
          int px = curX + col;
          int py = sekStartY + row;
          if (px >= 0 && px < MATRIX_W && py >= 0 && py < MATRIX_H) {
            int idx = olb_xy(px, py);
            if (idx >= 0) leds[idx] = getGradientColor(py);
          }
        }
      }
    }
  }
}

} // namespace game_4Pong


// ============================================================================
// CanoLbalt - namespace game_CanoLbalt
// ============================================================================
namespace game_CanoLbalt {

// NodeMCU 1.0 (ESP-12E Module) - Board: "NodeMCU 1.0 (ESP-12E Module)"
// Name: CanoLbalt


// ============================================================================
// 1. HARDWARE- UND PIN-DEFINITIONEN
// ============================================================================
static const auto PIN_LED = D4;
static const auto NUM_LEDS = 256;
static const auto MATRIX_WIDTH = 16;
static const auto MATRIX_HEIGHT = 16;
static const auto GLOBAL_BRIGHTNESS = 80;

static const auto PIN_BTN_GELB = 14;
static const auto PIN_BTN_GRUEN = 4;
static const auto PIN_BTN_WEISS = 5;
static const auto PIN_BTN_BLAU = 12;

static const auto NUM_PLAYERS = 4;

// ============================================================================
// 2. SPIELFLUSS & CONFIGURATION (ALLE FEATURE-SWITCHES AN EINEM ORT)
// ============================================================================
// --- DEV MODE SCHALTER ---
const bool DEV_MODE                   = false; // true = 4-Tasten-Cheat/Testmodus erlaubt, false = Exakt die 2 Duo-Tasten nötig

// --- BASE SPEED & PROGRESSION ---
float    SCROLL_SPEED_INIT_PX_SEC     = 6.0f;  // Startgeschwindigkeit (Pixel / Sekunde)
float    SCROLL_SPEED_MIN_PX_SEC      = 3.5f;  // Absolute Untergrenze
float    SCROLL_SPEED_MAX_PX_SEC      = 10.0f; // Absolute Obergrenze
uint32_t PROGRESSION_INTERVAL_MS      = 12000; // Alle X ms wird das Spiel schneller & Dächer kürzer
float    PROGRESSION_SPEED_FACTOR     = 1.08f; // Geschwindigkeitssteigerung (+8% pro Stufe)

// --- LÜCKEN UND DÄCHER (DAS PURE SPRING-SPIEL) ---
uint8_t  DACH_START_MIN               = 12;    // Mindestlänge Dach (in Spalten)
uint8_t  DACH_START_MAX               = 20;    // Maximallänge Dach (in Spalten)
uint8_t  DACH_ABSOLUT_MIN             = 6;     // Minimale Dachlänge bei hoher Progression

uint8_t  LUECKEN_START_MIN            = 1;     // Start Mindestlücke
uint8_t  LUECKEN_START_MAX            = 3;     // Start Maximallücke
uint8_t  LUECKEN_ABSOLUT_MIN          = 4;     // End-Mindestlücke nach Progression
uint8_t  LUECKEN_ABSOLUT_MAX          = 4;     // End-Maximallücke nach Progression
uint32_t LUECKEN_PROGRESSION_INTERVAL_MS = 10000; // Alle 10s wachsen die Lücken

// --- ZUSATZFEATURES (SETZE AUF 0, UM SIE VOLLSTÄNDIG DEAKTIVIEREN) ---
uint8_t  KISTEN_SPAWN_CHANCE_PERCENT  = 2;     // Chance (%) für Kisten auf Dächern pro Pixel (0 = AUS)
uint8_t  BRUECHIG_SPAWN_CHANCE_PERCENT= 0;     // Chance (%) für einstürzenden Boden (0 = AUS)
uint8_t  TAUBEN_SPAWN_CHANCE_PERCENT  = 0;     // Chance (%) für Tauben (0 = AUS)
uint8_t  GEFAHR_SPAWN_CHANCE_PERCENT  = 15;    // Chance (%) pro Sekunde für Trümmer (0 = AUS)

// --- TIMINGS UND FEINABSTIMMUNG ---
const uint32_t FRAME_DAUER_MS           = 25;    // 40 FPS Target
const uint32_t DUO_WINDOW_MS            = 400;   // Zeitfenster für gleichzeitiges Drücken
const uint32_t DUO_SWITCH_MS            = 8000;  // Neuer Duo-Wechsel-Intervall
const uint32_t DEBOUNCE_MS              = 30;    // Taster-Entprellzeit
const uint32_t BRUECHIG_VERZOEGERUNG_MS = 150;   // Verzögerung bis brüchiger Boden wegbricht
const uint32_t KISTEN_BREMSZEIT_MS      = 1500;  // Dauer Geschwindigkeitsverlust nach Kiste
const float    KISTEN_BREMSFAKTOR       = 0.60f; // Geschwindigkeit nach Kistenkollision (-40%)
const uint32_t GEFAHR_WARNDAUER_MS      = 600;   // Dauer Warnblinken vor Trümmereinschlag
const uint32_t GEFAHR_COOLDOWN_MS       = 5000;  // Mindestabstand zwischen Trümmern

// --- POSITIONEN (GSD KONFORM, 1 LED NACH OBEN VERSETZT) ---
const uint8_t  FIGUR_X                  = 4;     // Feste X-Position der Spielfigur
const uint8_t  BODEN_Y                  = 13;    // Y-Position der Dachoberkante (1 LED nach oben versetzt)
const uint8_t  FIGUR_STAND_Y            = 12;    // Y-Position Figur stehend (Y 12)

const uint8_t  MAX_PARTIKEL             = 24;    // Max. aktive Partikel (GSD Limit)
const uint8_t  RING_BUFFER_SIZE         = 60;    // Ringpuffergröße (GSD fordert min. 40)
const uint8_t  BG_PATTERN_SIZE          = 64;    // Parallax-Musterlänge

// GSD Farbdefinitionen
const CRGB COLOR_BACKGROUND   = CRGB(0, 0, 0);
const CRGB COLOR_PLAYER       = CRGB(240, 160, 120);
const CRGB COLOR_BODEN        = CRGB(60, 60, 60);
const CRGB COLOR_BRUECHIG     = CRGB(180, 80, 0);
const CRGB COLOR_KISTE        = CRGB(160, 80, 10);
const CRGB COLOR_MISSILE      = CRGB(255, 30, 0);
const CRGB COLOR_PIGEON       = CRGB(150, 150, 150);

const CRGB PLAYER_COLORS[NUM_PLAYERS] = {
  CRGB(255, 255, 0),   // 0: GELB  (Links)
  CRGB(0, 255, 0),     // 1: GRÜN  (Rechts)
  CRGB(255, 255, 255), // 2: WEISS (Unten)
  CRGB(0, 0, 255)      // 3: BLAU  (Hoch/Oben)
};

const uint8_t BUTTON_PINS[NUM_PLAYERS] = {
  PIN_BTN_GELB, PIN_BTN_GRUEN, PIN_BTN_WEISS, PIN_BTN_BLAU
};

// Verbindliche Sprungtrajektorie gemäß GSD v3 (30 Frames), halbierte Höhe
const int8_t JUMP_OFFSETS[30] = {
  0, -1, -2, -3, -4, -4, -4, -4, -4, -4,
 -4, -4, -4, -4, -4, -4, -4, -4, -4, -4,
 -4, -4, -3, -2, -2, -1, -1,  0,  0,  0
};

// Full 3x5 Bitmap Schrift für Ziffern 0-9 (GSD v3 Specification)
const uint16_t DIGITS_3X5[10] = {
  0x7B6F, // 0
  0x2C97, // 1
  0x73E7, // 2
  0x73CF, // 3
  0x5BC9, // 4
  0x79CF, // 5
  0x79EF, // 6
  0x7249, // 7
  0x7BEF, // 8
  0x7BCF  // 9
};

// ============================================================================
// GROSSES 5x8 PIXEL FONT SYSTEM FÜR INTRO (CANOLBALT)
// ============================================================================
struct TextChar5x8 {
  uint8_t rows[8];
  CRGB color;
};

const TextChar5x8 CANOLBALT_TEXT[] = {
  { {0x0F, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x0F}, CRGB(200, 200, 200) }, // C
  { {0x00, 0x00, 0x0E, 0x01, 0x0F, 0x19, 0x19, 0x0F}, CRGB(200, 200, 200) }, // a
  { {0x00, 0x00, 0x1A, 0x19, 0x19, 0x19, 0x19, 0x19}, CRGB(200, 200, 200) }, // n
  { {0x00, 0x00, 0x0E, 0x19, 0x19, 0x19, 0x19, 0x0E}, CRGB(0, 255, 230) },   // o <-- NEON-CYAN
  { {0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x1F}, CRGB(255, 230, 0) },   // L <-- GELB
  { {0x18, 0x18, 0x1A, 0x19, 0x19, 0x19, 0x19, 0x1E}, CRGB(0, 255, 230) },   // b <-- NEON-CYAN
  { {0x00, 0x00, 0x0E, 0x01, 0x0F, 0x19, 0x19, 0x0F}, CRGB(200, 200, 200) }, // a
  { {0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x0E}, CRGB(200, 200, 200) }, // l
  { {0x08, 0x08, 0x1E, 0x08, 0x08, 0x08, 0x08, 0x06}, CRGB(200, 200, 200) }  // t
};
const uint8_t CANOLBALT_LEN = 9;

// ============================================================================
// 4. STRUKTUREN UND DATENHALTUNG
// ============================================================================
enum GameState { STATE_INTRO, STATE_START, STATE_COUNTDOWN, STATE_PLAYING, STATE_GAMEOVER };

struct Spalte {
  bool boden;
  bool bruechig;
  uint32_t bruechigBetretenZeit;
  bool kiste;
  bool taube;
  bool gefahr;
};

struct BackgroundSpalte {
  uint8_t hoeheY;  
  CRGB farbe;      
  uint16_t windowMask;
};

struct Partikel {
  bool aktiv;
  float x, y;
  float vx, vy;
  uint32_t lebensdauerEnde;
  CRGB farbe;
};

struct GefahrObjekt {
  bool aktiv;
  uint32_t weltSpalte;
  uint32_t spawnZeit;
  bool istGefallen;
  uint8_t aktuellY;
};

// Globale Systemvariablen
GameState currentState = STATE_INTRO;

uint32_t lastFrameTime = 0;
uint32_t introStartTime = 0;
uint32_t lastDuoSwitchTime = 0;
uint32_t duoFirstPressTime = 0;
uint32_t gameStartTime = 0;
uint32_t gameOverStartTime = 0;
bool     gameOverShowScore = false;
uint32_t lastProgressionTime = 0;
uint32_t lastLueckenProgressionTime = 0;
uint32_t lastGefahrCheckTime = 0;

uint8_t activeDuoPlayer1 = 0;
uint8_t activeDuoPlayer2 = 1;
int8_t  firstPressPlayer = -1;

bool btnStatePrev[NUM_PLAYERS] = {HIGH, HIGH, HIGH, HIGH};
uint32_t btnDebounceTimer[NUM_PLAYERS] = {0, 0, 0, 0};

Spalte ringBuffer[RING_BUFFER_SIZE];
BackgroundSpalte bgSkyline[BG_PATTERN_SIZE];

uint32_t maxGeneratedWeltSpalte = 0; // Höchste Weltspalte, die bisher generiert wurde
uint32_t currentWeltSpalte = 0;       // Weltspalte, die sich visuell bei x=0 befindet
float    scrollAccu = 0.0f;
float    bgScrollAccu = 0.0f;
uint32_t scoreMeters = 0;

float    currentSpeed = 3.5f;
uint8_t  currentDachMin = 8;
uint8_t  currentDachMax = 14;
uint8_t  currentLueckeMin = 1;
uint8_t  currentLueckeMax = 3;

bool    isJumping = false;
uint8_t jumpFrame = 0;
int8_t  playerY = FIGUR_STAND_Y;

uint32_t kistenBremseEnde = 0;
GefahrObjekt aktiveGefahr = {false, 0, 0, false, 0};

Partikel partikelPuffer[MAX_PARTIKEL];

int8_t   shakeOffsetX = 0;
int8_t   shakeOffsetY = 0;
uint32_t shakeEnde = 0;
uint8_t  shakeIntensitaet = 0;

// ============================================================================
// 5. HELFER-FUNKTIONEN & PROTOTYPEN
// ============================================================================
void resetGame();
void initBackgroundSkyline();
void updateInput();
void updatePhysicsAndWorld(uint32_t now);
void checkGefahrenSpawns(uint32_t now);
void applyProgression(uint32_t now);
void spawnPartikel(float x, float y, float vx, float vy, uint32_t dauerMs, CRGB farbe);
void triggerShake(uint32_t dauerMs, uint8_t intensitaet);
void drawDigit(uint8_t digit, int8_t offsetX, int8_t offsetY, CRGB color);
void drawChar5x8(const uint8_t rows[8], int8_t offsetX, int8_t offsetY, CRGB color);
void selectNewDuo();
void drawPlayerIndicator(uint8_t player);
void generateSingleColumn(uint32_t targetWeltSpalte);
void renderIntroScreen(uint32_t now);
void renderStartScreen();
void renderCountdownScreen(uint32_t now);
void renderGameScreen();
void renderGameOverScreen(uint32_t now);

// ============================================================================
// 6. SETUP & MAIN LOOP
// ============================================================================
void setupGame() {
  FastLED.setBrightness(GLOBAL_BRIGHTNESS);
  FastLED.clear();

  randomSeed(analogRead(A0) + micros());
  initBackgroundSkyline();
  for (uint8_t i = 0; i < MAX_PARTIKEL; i++) partikelPuffer[i].aktiv = false;

  for (uint8_t i = 0; i < NUM_PLAYERS; i++) {
    btnStatePrev[i] = HIGH;
    btnDebounceTimer[i] = 0;
  }
  gameOverShowScore = false;
  gameOverStartTime = 0;
  gameStartTime = 0;
  firstPressPlayer = -1;
  lastFrameTime = 0;
  resetGame();
  currentState = STATE_INTRO;
  introStartTime = 0;
}

void loopGame() {
  if (olb_checkReturn()) return;
  uint32_t now = millis();
  if (now - lastFrameTime < FRAME_DAUER_MS) return;
  lastFrameTime = now;

  updateInput();

  switch (currentState) {
    case STATE_INTRO:
      renderIntroScreen(now);
      break;
    case STATE_START:
      renderStartScreen();
      break;
    case STATE_COUNTDOWN:
      if (now - gameStartTime >= 3000) {
        resetGame();
        currentState = STATE_PLAYING;
      } else {
        renderCountdownScreen(now);
      }
      break;
    case STATE_PLAYING:
      updatePhysicsAndWorld(now);
      renderGameScreen();
      break;
    case STATE_GAMEOVER:
      renderGameOverScreen(now);
      break;
  }

  FastLED.show();
}

// ============================================================================
// 7. LEVEL-GENERATOR & PARALLAX-INIT
// ============================================================================
void initBackgroundSkyline() {
  uint8_t col = 0;
  while (col < BG_PATTERN_SIZE) {
    uint8_t hausBreite = random(3, 7);
    uint8_t hausHoeheY = random(1, 7); 
    uint8_t shade = random(10, 25);
    CRGB hausFarbe = CRGB(shade / 2, shade / 2, shade);

    for (uint8_t b = 0; b < hausBreite && col < BG_PATTERN_SIZE; b++) {
      bgSkyline[col].hoeheY = hausHoeheY;
      bgSkyline[col].farbe = hausFarbe;
      bgSkyline[col].windowMask = 0;
      if (b % 2 == 0) {
        for (uint8_t y = hausHoeheY + 1; y <= 11; y += 2) {
          if (random(100) < 25) { 
            bgSkyline[col].windowMask |= (1 << y);
          }
        }
      }
      col++;
    }

    uint8_t luecke = random(1, 3);
    for (uint8_t l = 0; l < luecke && col < BG_PATTERN_SIZE; l++) {
      bgSkyline[col].hoeheY = 16; 
      bgSkyline[col].farbe = CRGB(0, 0, 0);
      bgSkyline[col].windowMask = 0;
      col++;
    }
  }
}

static uint8_t abschnittRest = 0;
static bool    isDachState = true;

void generateSingleColumn(uint32_t targetWeltSpalte) {
  uint8_t bufferIndex = targetWeltSpalte % RING_BUFFER_SIZE;

  // Garantiere freie Startzone
  if (targetWeltSpalte < 20) {
    Spalte s;
    s.boden = true;
    s.bruechig = false;
    s.bruechigBetretenZeit = 0;
    s.kiste = false;
    s.taube = false;
    s.gefahr = false;
    ringBuffer[bufferIndex] = s;
    maxGeneratedWeltSpalte = targetWeltSpalte;
    return;
  }

  if (abschnittRest == 0) {
    isDachState = !isDachState;
    if (isDachState) {
      abschnittRest = random(currentDachMin, currentDachMax + 1);
    } else {
      abschnittRest = random(currentLueckeMin, currentLueckeMax + 1);
    }
  }

  abschnittRest--;

  Spalte s;
  s.bruechigBetretenZeit = 0;
  s.gefahr = false;

  if (isDachState) {
    s.boden = true;
    s.bruechig = (BRUECHIG_SPAWN_CHANCE_PERCENT > 0) && (random(100) < BRUECHIG_SPAWN_CHANCE_PERCENT);
    s.kiste    = (KISTEN_SPAWN_CHANCE_PERCENT > 0) && (!s.bruechig) && (random(100) < KISTEN_SPAWN_CHANCE_PERCENT);
    s.taube    = (TAUBEN_SPAWN_CHANCE_PERCENT > 0) && (!s.bruechig) && (!s.kiste) && (random(100) < TAUBEN_SPAWN_CHANCE_PERCENT);
  } else {
    s.boden    = false;
    s.bruechig = false;
    s.kiste    = false;
    s.taube    = false;
  }

  ringBuffer[bufferIndex] = s;
  maxGeneratedWeltSpalte = targetWeltSpalte;
}

void resetGame() {
  currentWeltSpalte = 0;
  maxGeneratedWeltSpalte = 0;
  scrollAccu = 0.0f;
  bgScrollAccu = 0.0f;
  scoreMeters = 0;
  currentSpeed = SCROLL_SPEED_INIT_PX_SEC;
  currentDachMin = DACH_START_MIN;
  currentDachMax = DACH_START_MAX;
  currentLueckeMin = LUECKEN_START_MIN;
  currentLueckeMax = LUECKEN_START_MAX;

  isJumping = false;
  jumpFrame = 0;
  playerY = FIGUR_STAND_Y;

  firstPressPlayer = -1;
  kistenBremseEnde = 0;
  aktiveGefahr.aktiv = false;
  shakeEnde = 0;

  for (uint8_t i = 0; i < MAX_PARTIKEL; i++) partikelPuffer[i].aktiv = false;

  abschnittRest = 0;
  isDachState = true;

  for (uint32_t i = 0; i < 50; i++) {
    generateSingleColumn(i);
  }

  selectNewDuo();
  lastProgressionTime = millis();
  lastLueckenProgressionTime = millis();
  lastGefahrCheckTime = millis();
}

void applyProgression(uint32_t now) {
  // Speed & Dachverkürzung alle 12s
  if (now - lastProgressionTime >= PROGRESSION_INTERVAL_MS) {
    lastProgressionTime = now;

    currentSpeed *= PROGRESSION_SPEED_FACTOR;
    if (currentSpeed > SCROLL_SPEED_MAX_PX_SEC) {
      currentSpeed = SCROLL_SPEED_MAX_PX_SEC;
    }

    if (currentDachMin > DACH_ABSOLUT_MIN) currentDachMin--;
    if (currentDachMax > DACH_ABSOLUT_MIN + 2) currentDachMax--;
  }

  // Lückenvergrößerung alle 10s (von 1-3 schrittweise auf 3-5)
  if (now - lastLueckenProgressionTime >= LUECKEN_PROGRESSION_INTERVAL_MS) {
    lastLueckenProgressionTime = now;

    if (currentLueckeMin < LUECKEN_ABSOLUT_MIN) currentLueckeMin++;
    if (currentLueckeMax < LUECKEN_ABSOLUT_MAX) currentLueckeMax++;
  }
}

void checkGefahrenSpawns(uint32_t now) {
  if (GEFAHR_SPAWN_CHANCE_PERCENT == 0) return;
  if (aktiveGefahr.aktiv) return;
  if (currentWeltSpalte < 30) return;

  if (now - lastGefahrCheckTime >= 1000) {
    lastGefahrCheckTime = now;

    if (now - aktiveGefahr.spawnZeit >= GEFAHR_COOLDOWN_MS) {
      if (random(100) < GEFAHR_SPAWN_CHANCE_PERCENT) {
        aktiveGefahr.aktiv = true;
        aktiveGefahr.weltSpalte = currentWeltSpalte + 22;
        aktiveGefahr.spawnZeit = now;
        aktiveGefahr.istGefallen = false;
        aktiveGefahr.aktuellY = 1;
      }
    }
  }
}

void updateInput() {
  uint32_t now = millis();

  for (uint8_t i = 0; i < NUM_PLAYERS; i++) {
    bool rawState = digitalRead(BUTTON_PINS[i]);
    if (rawState != btnStatePrev[i] && (now - btnDebounceTimer[i] > DEBOUNCE_MS)) {
      btnDebounceTimer[i] = now;
      btnStatePrev[i] = rawState;

      if (rawState == LOW) { // Button gedrückt
        if (currentState == STATE_INTRO) {
          currentState = STATE_START;
          return;
        }

        if (currentState == STATE_START) {
          currentState = STATE_COUNTDOWN;
          gameStartTime = now;
          return;
        }

        if (currentState == STATE_GAMEOVER) {
          if (!gameOverShowScore) {
            gameOverShowScore = true;
          } else if (now - gameOverStartTime > 500) {
            currentState = STATE_START;
          }
          return;
        }

        if (currentState == STATE_PLAYING) {
          if (!DEV_MODE) {
            // STRICT MODE: Prüfe wie viele und welche Taster gedrückt sind
            uint8_t pressedCount = 0;
            bool wrongPressed = false;

            for (uint8_t p = 0; p < NUM_PLAYERS; p++) {
              if (digitalRead(BUTTON_PINS[p]) == LOW) {
                pressedCount++;
                if (p != activeDuoPlayer1 && p != activeDuoPlayer2) {
                  wrongPressed = true;
                }
              }
            }

            // Wenn mehr als 2 Tasten oder eine falsche Taste gedrückt ist: Abbrechen!
            if (pressedCount > 2 || wrongPressed) {
              firstPressPlayer = -1;
              return;
            }

            // Exakt einer der beiden Duo-Spieler gedrückt
            if (i == activeDuoPlayer1 || i == activeDuoPlayer2) {
              if (firstPressPlayer == -1) {
                firstPressPlayer = i;
                duoFirstPressTime = now;
              } else if (firstPressPlayer != i) {
                if (now - duoFirstPressTime <= DUO_WINDOW_MS) {
                  if (!isJumping) {
                    isJumping = true;
                    jumpFrame = 0;
                  }
                }
                firstPressPlayer = -1;
              }
            }
          } else {
            // DEV MODE: Beliebige Tasten erlaubt
            if (i == activeDuoPlayer1 || i == activeDuoPlayer2) {
              if (firstPressPlayer == -1) {
                firstPressPlayer = i;
                duoFirstPressTime = now;
              } else if (firstPressPlayer != i) {
                if (now - duoFirstPressTime <= DUO_WINDOW_MS) {
                  if (!isJumping) {
                    isJumping = true;
                    jumpFrame = 0;
                  }
                }
                firstPressPlayer = -1;
              }
            }
          }
        }
      }
    }
  }

  if (firstPressPlayer != -1 && (now - duoFirstPressTime > DUO_WINDOW_MS)) {
    firstPressPlayer = -1;
  }
}

void updatePhysicsAndWorld(uint32_t now) {
  applyProgression(now);
  checkGefahrenSpawns(now);

  float effectiveSpeed = currentSpeed;
  if (now < kistenBremseEnde) {
    effectiveSpeed *= KISTEN_BREMSFAKTOR;
  }
  if (effectiveSpeed < SCROLL_SPEED_MIN_PX_SEC) {
    effectiveSpeed = SCROLL_SPEED_MIN_PX_SEC;
  }

  scrollAccu += effectiveSpeed * (FRAME_DAUER_MS / 1000.0f);
  bgScrollAccu += (effectiveSpeed * 0.25f) * (FRAME_DAUER_MS / 1000.0f); 

  while (scrollAccu >= 1.0f) {
    scrollAccu -= 1.0f;
    currentWeltSpalte++;
    scoreMeters++;

    while (maxGeneratedWeltSpalte < currentWeltSpalte + 25) {
      if (olb_checkReturn()) return;
      yield();
      generateSingleColumn(maxGeneratedWeltSpalte + 1);
    }
  }

  if (isJumping) {
    bool duoHolding = (digitalRead(BUTTON_PINS[activeDuoPlayer1]) == LOW) || 
                      (digitalRead(BUTTON_PINS[activeDuoPlayer2]) == LOW);

    if (!duoHolding && jumpFrame < 15) {
      jumpFrame = 30 - jumpFrame;
    }

    playerY = FIGUR_STAND_Y + JUMP_OFFSETS[jumpFrame];
    jumpFrame++;

    if (jumpFrame >= 30) {
      isJumping = false;
      playerY = FIGUR_STAND_Y;
      selectNewDuo();
    }
  } else {
    playerY = FIGUR_STAND_Y;
  }

  uint32_t weltSpalteUnterFigur = currentWeltSpalte + FIGUR_X;
  uint8_t figurBufferIdx = weltSpalteUnterFigur % RING_BUFFER_SIZE;
  Spalte* curSpalte = &ringBuffer[figurBufferIdx];

  if (!isJumping) {
    if (!curSpalte->boden) {
      currentState = STATE_GAMEOVER;
      gameOverStartTime = now;
      gameOverShowScore = false;
      return;
    }

    if (curSpalte->gefahr) {
      currentState = STATE_GAMEOVER;
      gameOverStartTime = now;
      gameOverShowScore = false;
      return;
    }

    if (curSpalte->kiste) {
      kistenBremseEnde = now + KISTEN_BREMSZEIT_MS;
      curSpalte->kiste = false;
      spawnPartikel(FIGUR_X, BODEN_Y - 1, -0.8f, -0.5f, 400, COLOR_KISTE);
      spawnPartikel(FIGUR_X, BODEN_Y - 1, 0.8f, -0.5f, 400, COLOR_KISTE);
    }

    if (curSpalte->taube) {
      curSpalte->taube = false;
      for (uint8_t p = 0; p < 4; p++) {
        spawnPartikel(FIGUR_X, BODEN_Y - 1, random(-10, 10) / 10.0f, -1.0f - random(0, 10) / 10.0f, 500, COLOR_PIGEON);
      }
    }

    if (curSpalte->bruechig) {
      if (curSpalte->bruechigBetretenZeit == 0) {
        curSpalte->bruechigBetretenZeit = now;
      } else if (now - curSpalte->bruechigBetretenZeit > BRUECHIG_VERZOEGERUNG_MS) {
        curSpalte->boden = false;
        spawnPartikel(FIGUR_X, BODEN_Y, -0.5f, 0.5f, 300, COLOR_BRUECHIG);
        spawnPartikel(FIGUR_X, BODEN_Y, 0.5f, 0.5f, 300, COLOR_BRUECHIG);
        currentState = STATE_GAMEOVER;
        gameOverStartTime = now;
        gameOverShowScore = false;
        return;
      }
    }
  }

  if (aktiveGefahr.aktiv) {
    if (!aktiveGefahr.istGefallen) {
      if (now - aktiveGefahr.spawnZeit > GEFAHR_WARNDAUER_MS) {
        aktiveGefahr.istGefallen = true;
        aktiveGefahr.aktuellY = 1;
      }
    } else {
      aktiveGefahr.aktuellY += 2;
      if (aktiveGefahr.aktuellY >= BODEN_Y) {
        int32_t relX = (int32_t)aktiveGefahr.weltSpalte - (int32_t)currentWeltSpalte;
        if (relX >= 0 && relX < 16) {
          uint8_t bIdx = aktiveGefahr.weltSpalte % RING_BUFFER_SIZE;
          if (ringBuffer[bIdx].boden) {
            ringBuffer[bIdx].gefahr = true;
            spawnPartikel(relX, BODEN_Y, -0.5f, -0.5f, 300, COLOR_MISSILE);
            spawnPartikel(relX, BODEN_Y,  0.5f, -0.5f, 300, COLOR_MISSILE);
            triggerShake(200, 1);
          }
        }
        aktiveGefahr.aktiv = false;
      }
    }
  }

  for (uint8_t i = 0; i < MAX_PARTIKEL; i++) {
    if (partikelPuffer[i].aktiv) {
      if (now >= partikelPuffer[i].lebensdauerEnde) {
        partikelPuffer[i].aktiv = false;
      } else {
        partikelPuffer[i].x += partikelPuffer[i].vx;
        partikelPuffer[i].y += partikelPuffer[i].vy;
      }
    }
  }

  if (now < shakeEnde) {
    shakeOffsetX = random(-shakeIntensitaet, shakeIntensitaet + 1);
    shakeOffsetY = random(-shakeIntensitaet, shakeIntensitaet + 1);
  } else {
    shakeOffsetX = 0;
    shakeOffsetY = 0;
  }
}

void selectNewDuo() {
  uint8_t p1 = random(NUM_PLAYERS);
  uint8_t p2 = random(NUM_PLAYERS);
  while (p2 == p1) {
    p2 = random(NUM_PLAYERS);
  }
  activeDuoPlayer1 = p1;
  activeDuoPlayer2 = p2;
}

void spawnPartikel(float x, float y, float vx, float vy, uint32_t dauerMs, CRGB farbe) {
  for (uint8_t i = 0; i < MAX_PARTIKEL; i++) {
    if (!partikelPuffer[i].aktiv) {
      partikelPuffer[i].aktiv = true;
      partikelPuffer[i].x = x;
      partikelPuffer[i].y = y;
      partikelPuffer[i].vx = vx;
      partikelPuffer[i].vy = vy;
      partikelPuffer[i].lebensdauerEnde = millis() + dauerMs;
      partikelPuffer[i].farbe = farbe;
      return;
    }
  }
}

void triggerShake(uint32_t dauerMs, uint8_t intensitaet) {
  shakeEnde = millis() + dauerMs;
  shakeIntensitaet = intensitaet;
}

void drawChar5x8(const uint8_t rows[8], int8_t offsetX, int8_t offsetY, CRGB color) {
  for (uint8_t r = 0; r < 8; r++) {
    for (uint8_t c = 0; c < 5; c++) {
      if ((rows[r] >> (4 - c)) & 0x01) {
        int8_t x = offsetX + c;
        int8_t y = offsetY + r;
        if (x >= 0 && x < 16 && y >= 0 && y < 16) {
          leds[olb_xy(x, y)] = color;
        }
      }
    }
  }
}

void renderIntroScreen(uint32_t now) {
  FastLED.clear();
  if (introStartTime == 0) introStartTime = now;

  int16_t scrollX = 16 - (int16_t)((now - introStartTime) / 90);

  int16_t currentX = scrollX;
  for (uint8_t i = 0; i < CANOLBALT_LEN; i++) {
    drawChar5x8(CANOLBALT_TEXT[i].rows, currentX, 4, CANOLBALT_TEXT[i].color);
    currentX += 6;
  }

  if (currentX < -2) {
    currentState = STATE_START;
  }
}

void renderStartScreen() {
  FastLED.clear();
  for (uint8_t y = 0; y < 16; y++) {
    for (uint8_t x = 0; x < 16; x++) {
      uint8_t p = (y < 8) ? ((x < 8) ? 0 : 1) : ((x < 8) ? 2 : 3);
      leds[olb_xy(x, y)] = PLAYER_COLORS[p];
    }
  }
}

void renderCountdownScreen(uint32_t now) {
  FastLED.clear();
  uint32_t elapsed = now - gameStartTime;
  uint8_t step = 3 - (elapsed / 1000);

  for (uint8_t b = 0; b < step; b++) {
    for (uint8_t x = 2; x < 14; x++) {
      leds[olb_xy(x, 12 - (b * 4))] = CRGB(255, 0, 0);
      leds[olb_xy(x, 13 - (b * 4))] = CRGB(255, 0, 0);
    }
  }
}

void drawPlayerIndicator(uint8_t player) {
  CRGB col = PLAYER_COLORS[player];
  switch (player) {
    case 0: // Links (Gelb - D5/GPIO14)
      leds[olb_xy(0, 7)] = col;
      leds[olb_xy(0, 8)] = col;
      break;
    case 1: // Rechts (Grün - D2/GPIO4)
      leds[olb_xy(15, 7)] = col;
      leds[olb_xy(15, 8)] = col;
      break;
    case 2: // Unten (Weiß - D1/GPIO5)
      leds[olb_xy(7, 15)] = col;
      leds[olb_xy(8, 15)] = col;
      break;
    case 3: // Hoch / Oben (Blau - D6/GPIO12)
      leds[olb_xy(7, 0)] = col;
      leds[olb_xy(8, 0)] = col;
      break;
  }
}

void renderGameScreen() {
  FastLED.clear();

  uint32_t bgOffset = (uint32_t)bgScrollAccu;
  for (uint8_t x = 0; x < 16; x++) {
    uint8_t bgIdx = (bgOffset + x) % BG_PATTERN_SIZE;
    BackgroundSpalte bgCol = bgSkyline[bgIdx];

    for (uint8_t y = bgCol.hoeheY; y <= 12; y++) {
      if (y >= 1 && y <= 14) {
        leds[olb_xy(x, y)] = bgCol.farbe;
      }
    }
    for (uint8_t y = bgCol.hoeheY + 1; y <= 12; y++) {
      if (y >= 1 && y <= 14 && ((bgCol.windowMask >> y) & 0x01)) {
        leds[olb_xy(x, y)] = CRGB(153, 144, 90); // 60% Helligkeit von CRGB(255, 240, 150)
      }
    }
  }

  CRGB farbeHell   = COLOR_BODEN;
  CRGB farbeDunkel = CRGB(farbeHell.r / 2, farbeHell.g / 2, farbeHell.b / 2);

  for (uint8_t rx = 0; rx < 16; rx++) {
    uint32_t targetWeltSpalte = currentWeltSpalte + rx;
    uint8_t bufferIdx = targetWeltSpalte % RING_BUFFER_SIZE;
    Spalte s = ringBuffer[bufferIdx];

    if (s.boden) {
      CRGB dachFarbeOben;
      CRGB dachFarbeUnten;

      if (s.gefahr) { 
        dachFarbeOben = COLOR_MISSILE;
        uint8_t patternStep = targetWeltSpalte % 3;
        dachFarbeUnten = (patternStep == 1) ? farbeDunkel : farbeHell;
      } else if (s.bruechig) {
        dachFarbeOben  = COLOR_BRUECHIG;
        dachFarbeUnten = COLOR_BRUECHIG;
      } else {
        uint8_t patternStep = targetWeltSpalte % 3;
        dachFarbeOben  = (patternStep == 0) ? farbeDunkel : farbeHell;
        dachFarbeUnten = (patternStep == 1) ? farbeDunkel : farbeHell;
      }

      int8_t ry1 = BODEN_Y + shakeOffsetY;       // y = 13
      int8_t ry2 = (BODEN_Y + 1) + shakeOffsetY; // y = 14

      if (ry1 >= 1 && ry1 <= 14) leds[olb_xy(rx, ry1)] = dachFarbeOben;
      if (ry2 >= 1 && ry2 <= 14) leds[olb_xy(rx, ry2)] = dachFarbeUnten;

      if (s.kiste) {
        int8_t ryKiste = (BODEN_Y - 1) + shakeOffsetY;
        if (ryKiste >= 1 && ryKiste <= 14) leds[olb_xy(rx, ryKiste)] = COLOR_KISTE;
      }

      if (s.taube) {
        int8_t ryTaube = (BODEN_Y - 1) + shakeOffsetY;
        if (ryTaube >= 1 && ryTaube <= 14) leds[olb_xy(rx, ryTaube)] = COLOR_PIGEON;
      }
    }
  }

  if (aktiveGefahr.aktiv) {
    int32_t relX = (int32_t)aktiveGefahr.weltSpalte - (int32_t)currentWeltSpalte;
    relX += shakeOffsetX;

    if (relX >= 0 && relX < 16) {
      if (!aktiveGefahr.istGefallen) {
        if ((millis() / 150) % 2 == 0) {
          leds[olb_xy(relX, 1)] = COLOR_MISSILE;
        }
      } else {
        int8_t ry = aktiveGefahr.aktuellY + shakeOffsetY;
        if (ry >= 1 && ry <= 14) {
          leds[olb_xy(relX, ry)] = COLOR_MISSILE;
        }
      }
    }
  }

  int8_t prx = FIGUR_X + shakeOffsetX;
  int8_t pry = playerY + shakeOffsetY;
  if (prx >= 0 && prx < 16 && pry >= 1 && pry <= 14) {
    leds[olb_xy(prx, pry)] = COLOR_PLAYER;
  }

  for (uint8_t i = 0; i < MAX_PARTIKEL; i++) {
    if (partikelPuffer[i].aktiv) {
      int16_t px = (int16_t)partikelPuffer[i].x + shakeOffsetX;
      int16_t py = (int16_t)partikelPuffer[i].y + shakeOffsetY;
      if (px >= 0 && px < 16 && py >= 1 && py <= 14) {
        leds[olb_xy(px, py)] = partikelPuffer[i].farbe;
      }
    }
  }

  // Duo-Anzeige an den jeweiligen Seiten (je 2 LEDs mittig vor dem Button)
  drawPlayerIndicator(activeDuoPlayer1);
  drawPlayerIndicator(activeDuoPlayer2);
}

void renderGameOverScreen(uint32_t now) {
  uint32_t elapsed = now - gameOverStartTime;
  FastLED.clear();

  if (elapsed < 600 && !gameOverShowScore) {
    if ((elapsed / 150) % 2 == 0) {
      for (int i = 0; i < NUM_LEDS; i++) leds[i] = CRGB(255, 0, 0);
    }
  } else {
    gameOverShowScore = true;
    uint16_t score = scoreMeters;
    if (score < 1000) {
      uint8_t d100 = score / 100;
      uint8_t d10 = (score / 10) % 10;
      uint8_t d1 = score % 10;

      if (score >= 100) {
        drawDigit(d100, 1, 5, CRGB(255, 255, 255));
        drawDigit(d10, 6, 5, CRGB(255, 255, 255));
        drawDigit(d1, 11, 5, CRGB(255, 255, 255));
      } else if (score >= 10) {
        drawDigit(d10, 4, 5, CRGB(255, 255, 255));
        drawDigit(d1, 9, 5, CRGB(255, 255, 255));
      } else {
        drawDigit(d1, 6, 5, CRGB(255, 255, 255));
      }
    } else {
      char buf[6];
      snprintf(buf, sizeof(buf), "%u", score);
      uint8_t len = strlen(buf);

      uint32_t digitPhase = (elapsed - 600) / 600;
      uint8_t showDigitIndex = min((uint32_t)len - 1, digitPhase);

      drawDigit(buf[showDigitIndex] - '0', 6, 5, CRGB(255, 255, 255));
    }
  }
}

void drawDigit(uint8_t digit, int8_t offsetX, int8_t offsetY, CRGB color) {
  if (digit > 9) return;
  uint16_t bitmap = DIGITS_3X5[digit];
  for (uint8_t row = 0; row < 5; row++) {
    for (uint8_t col = 0; col < 3; col++) {
      uint8_t bitIndex = (4 - row) * 3 + (2 - col);
      if ((bitmap >> bitIndex) & 0x01) {
        int8_t x = offsetX + col;
        int8_t y = offsetY + row;
        if (x >= 0 && x < 16 && y >= 0 && y < 16) {
          leds[olb_xy(x, y)] = color;
        }
      }
    }
  }
}

} // namespace game_CanoLbalt



// ============================================================================
// Frog - namespace game_Frog
// ============================================================================
namespace game_Frog {

// NodeMCU 1.0 (ESP-12E Module)
// Name: Frog

// ── Defines ──────────────────────────────────────────────
static const auto LED_PIN = D4;
static const auto NUM_LEDS = 256;
static const auto MATRIX_W = 16;
static const auto MATRIX_H = 16;
static const auto BRIGHTNESS = 51;

static const auto BTN_LEFT = D5;
static const auto BTN_RIGHT = D2;
static const auto BTN_DOWN = D1;
static const auto BTN_UP = D6;

static const auto DEBOUNCE_MS = 30;

static const auto ROW_GOAL = 0;
static const auto ROW_WATER_TOP = 1;
static const auto ROW_WATER_BOT = 5;
static const auto ROW_SAFE_MID = 6;
static const auto ROW_ROAD_TOP = 7;
static const auto ROW_ROAD_BOT = 13;
static const auto ROW_START = 15;

static const auto LOG_LEN = 4;
static const auto CAR_LEN = 2;

// Mindest- und Maximalabstand zwischen den 2 Autos (in Pixel)
static const auto CAR_GAP_MIN = 2;
static const auto CAR_GAP_MAX = 7;

static const auto BASE_INTERVAL = 600;
static const auto MIN_INTERVAL = 80;

static const auto TOTAL_LANES = 12;
static const auto NUM_GOALS = 4;

static const auto SPEED_EVERY_FLIES = 1;
static const auto SPEED_PERCENT_PER_STEP = 10;

// ── Glühwürmchen-Defines ─────────────────────────────────
static const auto MAX_FIREFLIES = 3;
static const auto FIREFLY_BASE_NEEDED = 2;
static const auto FIREFLY_SPAWN_CHANCE = 25;
static const auto FIREFLY_PULSE_SPEED = 6;

static const CRGB COL_FROG = CRGB(0,255,0);
static const CRGB COL_CAR = CRGB(255,50,0);
static const CRGB COL_LOG = CRGB(139,69,19);
static const CRGB COL_WATER = CRGB(0,0,180);
static const CRGB COL_ROAD = CRGB(60,60,60);
static const CRGB COL_SAFE = CRGB(0,80,0);
static const CRGB COL_GOAL = CRGB(255,215,0);
static const CRGB COL_GOAL_REACH = CRGB(255,255,0);
static const CRGB COL_FLY = CRGB(255,100,255);
static const CRGB COL_FIREFLY = CRGB(255,255,120);

// ── Titelbild 16x16 (0xRRGGBB) ───────────────────────────
const uint32_t titleBitmap[16][16] = {
  { 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19 },
  { 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19 },
  { 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0xFFFFFF, 0x000A19 },
  { 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0xFF64FF },
  { 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19 },
  { 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x14C828, 0x000A19, 0x14C828, 0x000A19, 0x000A19, 0xFF3C3C, 0x000A19 },
  { 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x14C828, 0xFFFFFF, 0x14C828, 0xFFFFFF, 0x14C828, 0xFF3C3C, 0x000A19, 0x000A19 },
  { 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x14C828, 0x000000, 0x14C828, 0x000000, 0x14C828, 0x000A19, 0x000A19, 0x000A19 },
  { 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x14C828, 0x14C828, 0x0A7814, 0x0A7814, 0x14C828, 0x000A19, 0x000A19, 0x000A19 },
  { 0x000A19, 0x000A19, 0x000A19, 0x000A19, 0x14C828, 0x14C828, 0x14C828, 0x14C828, 0x14C828, 0x14C828, 0x14C828, 0x14C828, 0x000A19, 0x000A19, 0x000A19, 0x000A19 },
  { 0x000A19, 0x006400, 0x000A19, 0x000A19, 0x14C828, 0x14C828, 0x14C828, 0x14C828, 0x14C828, 0x14C828, 0x14C828, 0x14C828, 0x000A19, 0x000A19, 0x006400, 0x000A19 },
  { 0x000A19, 0x006400, 0x000A19, 0x000A19, 0x14C828, 0x14C828, 0x14C828, 0x14C828, 0x14C828, 0x14C828, 0x14C828, 0x14C828, 0x000A19, 0x000A19, 0x006400, 0x000A19 },
  { 0x003C00, 0x003C00, 0x0A7814, 0x0A7814, 0x0A7814, 0x0A7814, 0x0A7814, 0x0A7814, 0x0A7814, 0x0A7814, 0x0A7814, 0x0A7814, 0x0A7814, 0x0A7814, 0x003C00, 0x003C00 },
  { 0x003C00, 0x003C00, 0x0A7814, 0x0A7814, 0x003C00, 0x0A7814, 0x003C00, 0x003C00, 0x003C00, 0x003C00, 0x0A7814, 0x003C00, 0x0A7814, 0x0A7814, 0x003C00, 0x003C00 },
  { 0x003C00, 0x003C00, 0x003C00, 0x003C00, 0x003C00, 0x003C00, 0x003C00, 0x003C00, 0x003C00, 0x003C00, 0x003C00, 0x003C00, 0x003C00, 0x003C00, 0x003C00, 0x003C00 },
  { 0x003C00, 0x003C00, 0x003C00, 0x003C00, 0x003C00, 0x003C00, 0x003C00, 0x003C00, 0x003C00, 0x003C00, 0x003C00, 0x003C00, 0x003C00, 0x003C00, 0x003C00, 0x003C00 }
};

// ── Structs ──────────────────────────────────────────────
struct Lane {
  int  row;
  int  pos;   // Auto 1 (Logs: einzige Position)
  int  pos2;  // Auto 2 (nur für Autos genutzt)
  int  len;
  int  dir;
  bool isLog;
  bool hasSecondCar; // ob Auto 2 aktiv ist
};

struct Button {
  uint8_t       pin;
  bool          lastState;
  unsigned long lastTime;
  bool          pressed;
};

struct Firefly {
  bool active;
  bool onLog;     // true = sitzt auf einem Log (driftet mit), false = auf der Straße (fest)
  int  laneIndex; // Index in lanes[] (Zeile)
  int  x;         // aktuelle X-Position (nur bei Straßen-Glühwürmchen relevant/fest)
  int  offsetInLog; // Position relativ zum Log-Start (bei onLog == true)
};

// ── Prototypen ───────────────────────────────────────────
void initGame();
void initGoals();
void initLanes();
void nextRound();
void updateSpeed();
void showStartScreen();
void showGameOver();
void handleButtons();
bool btnJustPressed(Button &b);
void updateLanes();
void checkCollision();
void loseLife();
void drawFrame();
void drawHUD();
void setPixel(int x, int y, CRGB color);
bool frogOnLog(int &outDrift);
bool frogHitCar();
uint32_t getTrueRandom();

// Firefly-Prototypen
void initFireflies();
void updateFireflies();
void trySpawnFirefly();
void drawFireflies();
void checkFireflyCollision();
int  firefliesNeeded();
int  firefliesActiveCount();

// ── Globale Variablen ────────────────────────────────────

Button btnL = {BTN_LEFT,  false, 0, false};
Button btnR = {BTN_RIGHT, false, 0, false};
Button btnD = {BTN_DOWN,  false, 0, false};
Button btnU = {BTN_UP,    false, 0, false};

int  frogX, frogY;
int  level;
int  lives;
int  totalFliesCaught;
bool waitForRestart;
bool gameStarted;

unsigned long lastMoveTime;
unsigned long moveInterval;

unsigned long gameOverTime = 0;

// ── Zielpunkte ───────────────────────────────────────────
const int goalX[NUM_GOALS] = {2, 6, 10, 14};
bool      goalReached[NUM_GOALS];
int       goalsLeft;

// ── Glühwürmchen-Variablen ───────────────────────────────
Firefly  fireflies[MAX_FIREFLIES];
int      firefliesCollectedThisLevel;
unsigned long lastFireflySpawnCheck;
bool     goalsUnlocked;

// ── Lane-Konfiguration ───────────────────────────────────
const int  laneRows[TOTAL_LANES]  = { 1,  2,  3,  4,  5,
                                       7,  8,  9, 10, 11, 12, 13};
const int  laneDirs[TOTAL_LANES]  = { 1, -1,  1, -1,  1,
                                      -1,  1, -1,  1, -1,  1, -1};
const bool laneIsLog[TOTAL_LANES] = {true,  true,  true,  true,  true,
                                     false, false, false, false, false, false, false};
const int  laneLen[TOTAL_LANES]   = {LOG_LEN, LOG_LEN, LOG_LEN, LOG_LEN, LOG_LEN,
                                     CAR_LEN, CAR_LEN, CAR_LEN, CAR_LEN, CAR_LEN, CAR_LEN, CAR_LEN};

Lane lanes[TOTAL_LANES];

// ── Echter Zufallsgenerator ───────────────────────────────
uint32_t getTrueRandom() {
  uint32_t seed = 0;
  for (int i = 0; i < 32; i++) {
    seed = (seed << 1) | (analogRead(A0) & 1);
    delayMicroseconds(50);
  }
  return seed;
}

// ── Tempo berechnen ──────────────────────────────────────
void updateSpeed() {
  int steps = totalFliesCaught / SPEED_EVERY_FLIES;
  float interval = BASE_INTERVAL;
  float factor   = 1.0f - (SPEED_PERCENT_PER_STEP / 100.0f);
  for (int s = 0; s < steps; s++) interval *= factor;
  moveInterval = (unsigned long)max((float)MIN_INTERVAL, interval);

  Serial.print("Tempo: Fliegen="); Serial.print(totalFliesCaught);
  Serial.print("  Intervall=");    Serial.println(moveInterval);
}

// ── Lane-Init (mit zufälligem Auto-Abstand, jede 2. Fahrspur nur 1 Auto) ──
void initLanes() {
  int roadLaneCounter = 0;

  for (int i = 0; i < TOTAL_LANES; i++) {
    lanes[i].row   = laneRows[i];
    lanes[i].dir   = laneDirs[i];
    lanes[i].isLog = laneIsLog[i];
    lanes[i].len   = laneLen[i];
    lanes[i].pos   = random(0, MATRIX_W);

    if (!laneIsLog[i]) {
      bool secondCar = (roadLaneCounter % 2 == 0);
      lanes[i].hasSecondCar = secondCar;
      if (secondCar) {
        int gap = random(CAR_GAP_MIN, CAR_GAP_MAX + 1);
        lanes[i].pos2 = ((lanes[i].pos - (CAR_LEN + gap)) % MATRIX_W
                          + MATRIX_W) % MATRIX_W;
      } else {
        lanes[i].pos2 = -1000;
      }
      roadLaneCounter++;
    } else {
      lanes[i].pos2 = 0;
      lanes[i].hasSecondCar = false;
    }
  }
}

// ── setup() ──────────────────────────────────────────────
void setupGame() {
  Serial.println("openLUXbox Frogger startet...");
  FastLED.setBrightness(BRIGHTNESS);
  FastLED.clear();
  FastLED.show();

  randomSeed(getTrueRandom());

  btnL.lastState = false; btnL.lastTime = 0; btnL.pressed = false;
  btnR.lastState = false; btnR.lastTime = 0; btnR.pressed = false;
  btnD.lastState = false; btnD.lastTime = 0; btnD.pressed = false;
  btnU.lastState = false; btnU.lastTime = 0; btnU.pressed = false;

  gameStarted    = false;
  waitForRestart = false;
  moveInterval   = BASE_INTERVAL;
  level          = 1;
  lives          = 3;
  totalFliesCaught = 0;
  frogX          = MATRIX_W / 2;
  frogY          = ROW_START;

  showStartScreen();
}

// ── loop() ───────────────────────────────────────────────
void loopGame() {
  if (olb_checkReturn()) return;
  handleButtons();

  if (!gameStarted) {
    if (btnL.pressed || btnR.pressed || btnU.pressed || btnD.pressed) {
      gameStarted = true;
      initGame();
    }
    return;
  }

  if (waitForRestart) {
    if (btnL.pressed || btnR.pressed || btnU.pressed || btnD.pressed) {
      gameStarted    = false;
      waitForRestart = false;
      showStartScreen();
    }
    return;
  }

  // Frosch bewegen
  if (btnU.pressed && frogY > ROW_GOAL)    frogY--;
  if (btnD.pressed && frogY < ROW_START)   frogY++;
  if (btnL.pressed && frogX > 0)           frogX--;
  if (btnR.pressed && frogX < MATRIX_W-1)  frogX++;

  // Takt: Spuren + Log-Drift
  unsigned long now = millis();
  if (now - lastMoveTime >= moveInterval) {
    lastMoveTime = now;

    if (frogY >= ROW_WATER_TOP && frogY <= ROW_WATER_BOT) {
      int drift = 0;
      if (frogOnLog(drift))
        frogX = constrain(frogX + drift, 0, MATRIX_W - 1);
    }

    updateLanes();
    updateFireflies();
  }

  // Zufälliger Spawn-Versuch für Glühwürmchen (einmal pro Sekunde geprüft)
  if (now - lastFireflySpawnCheck >= 1000) {
    lastFireflySpawnCheck = now;
    trySpawnFirefly();
  }

  checkCollision();
  if (olb_returnRequested()) return;
  if (waitForRestart) return;

  checkFireflyCollision();
  drawFrame();
  FastLED.show();
  if (!olb_waitMs(16)) return;
}

// ── initGame() ───────────────────────────────────────────
void initGame() {
  level            = 1;
  lives            = 3;
  totalFliesCaught = 0;
  waitForRestart   = false;
  moveInterval     = BASE_INTERVAL;
  lastMoveTime     = millis();
  frogX            = MATRIX_W / 2;
  frogY            = ROW_START;

  initLanes();
  initGoals();
  initFireflies();
  Serial.print("Level "); Serial.println(level);
}

// ── initGoals() ──────────────────────────────────────────
void initGoals() {
  goalsLeft = NUM_GOALS;
  for (int i = 0; i < NUM_GOALS; i++)
    goalReached[i] = false;
}

// ── nextRound() ──────────────────────────────────────────
void nextRound() {
  level++;
  initLanes();
  initGoals();
  initFireflies();

  frogX = MATRIX_W / 2;
  frogY = ROW_START;

  fill_solid(leds, NUM_LEDS, COL_GOAL_REACH);
  FastLED.show();
  if (!olb_waitMs(600)) return;

  Serial.print("Runde! Level "); Serial.print(level);
  Serial.print("  Intervall=");  Serial.println(moveInterval);
}

// ── Button-Handling ──────────────────────────────────────
void handleButtons() {
  btnL.pressed = btnJustPressed(btnL);
  btnR.pressed = btnJustPressed(btnR);
  btnU.pressed = btnJustPressed(btnU);
  btnD.pressed = btnJustPressed(btnD);
}

bool btnJustPressed(Button &b) {
  bool          current = (digitalRead(b.pin) == LOW);
  unsigned long now     = millis();
  if (current && !b.lastState && (now - b.lastTime >= DEBOUNCE_MS)) {
    b.lastState = true;
    b.lastTime  = now;
    return true;
  }
  if (!current) b.lastState = false;
  return false;
}

// ── Spuren bewegen ───────────────────────────────────────
void updateLanes() {
  for (int i = 0; i < TOTAL_LANES; i++) {
    lanes[i].pos += lanes[i].dir;
    if (lanes[i].pos >= MATRIX_W) lanes[i].pos = 0;
    if (lanes[i].pos < 0)         lanes[i].pos = MATRIX_W - 1;

    if (!lanes[i].isLog && lanes[i].hasSecondCar) {
      lanes[i].pos2 += lanes[i].dir;
      if (lanes[i].pos2 >= MATRIX_W) lanes[i].pos2 = 0;
      if (lanes[i].pos2 < 0)         lanes[i].pos2 = MATRIX_W - 1;
    }
  }
}

// ── Log-Check ────────────────────────────────────────────
bool frogOnLog(int &outDrift) {
  for (int i = 0; i < TOTAL_LANES; i++) {
    if (!lanes[i].isLog)       continue;
    if (lanes[i].row != frogY) continue;
    for (int l = 0; l < lanes[i].len; l++) {
      if ((lanes[i].pos + l) % MATRIX_W == frogX) {
        outDrift = lanes[i].dir;
        return true;
      }
    }
  }
  outDrift = 0;
  return false;
}

// ── Auto-Treffer-Check (Hilfsfunktion) ───────────────────
bool frogHitCar() {
  for (int i = 0; i < TOTAL_LANES; i++) {
    if (lanes[i].isLog)        continue;
    if (lanes[i].row != frogY) continue;
    for (int l = 0; l < lanes[i].len; l++) {
      if ((lanes[i].pos  + l) % MATRIX_W == frogX) return true;
      if (lanes[i].hasSecondCar && (lanes[i].pos2 + l) % MATRIX_W == frogX) return true;
    }
  }
  return false;
}

// ── Kollision ────────────────────────────────────────────
void checkCollision() {

  // Zielzeile
  if (frogY == ROW_GOAL) {
    if (!goalsUnlocked) {
      frogY = ROW_WATER_TOP;
      return;
    }

    for (int i = 0; i < NUM_GOALS; i++) {
      if (!goalReached[i] && frogX == goalX[i]) {
        goalReached[i] = true;
        goalsLeft--;
        totalFliesCaught++;
        updateSpeed();

        Serial.print("Fliege #"); Serial.print(totalFliesCaught);
        Serial.print(" – noch "); Serial.print(goalsLeft);
        Serial.println(" offen");

        if (goalsLeft <= 0) {
          nextRound();
        } else {
          goalsUnlocked = false;
          firefliesCollectedThisLevel = 0;
          initFireflies();
          frogX = MATRIX_W / 2;
          frogY = ROW_START;
        }
        return;
      }
    }
    frogY = ROW_WATER_TOP;
    return;
  }

  // Wasserzone
  if (frogY >= ROW_WATER_TOP && frogY <= ROW_WATER_BOT) {
    int drift = 0;
    if (!frogOnLog(drift)) loseLife();
    return;
  }

  // Straße
  if (frogY >= ROW_ROAD_TOP && frogY <= ROW_ROAD_BOT) {
    if (frogHitCar()) loseLife();
  }
}

// ── Leben verlieren ──────────────────────────────────────
void loseLife() {
  lives--;
  Serial.print("Leben übrig: "); Serial.println(lives);

  for (int i = 0; i < 3; i++) {
    fill_solid(leds, NUM_LEDS, CRGB(180, 0, 0));
    FastLED.show();
    if (!olb_waitMs(150)) return;
    FastLED.clear();
    FastLED.show();
    if (!olb_waitMs(150)) return;
  }

  if (lives <= 0) {
    showGameOver();
    gameOverTime   = millis();
    waitForRestart = true;
  } else {
    frogX = MATRIX_W / 2;
    frogY = ROW_START;
  }
}

// ═══════════════════════════════════════════════════════
// ── GLÜHWÜRMCHEN-LOGIK ───────────────────────────────────
// ═══════════════════════════════════════════════════════

int firefliesNeeded() {
  return FIREFLY_BASE_NEEDED + (level - 1);
}

int firefliesActiveCount() {
  int c = 0;
  for (int i = 0; i < MAX_FIREFLIES; i++)
    if (fireflies[i].active) c++;
  return c;
}

void initFireflies() {
  for (int i = 0; i < MAX_FIREFLIES; i++)
    fireflies[i].active = false;
  firefliesCollectedThisLevel = 0;
  goalsUnlocked = false;
  lastFireflySpawnCheck = millis();
}

void trySpawnFirefly() {
  if (goalsUnlocked) return;

  int stillNeeded = firefliesNeeded() - firefliesCollectedThisLevel - firefliesActiveCount();
  if (stillNeeded <= 0) return;
  if ((int)random(0, 100) >= FIREFLY_SPAWN_CHANCE) return;

  int slot = -1;
  for (int i = 0; i < MAX_FIREFLIES; i++) {
    if (!fireflies[i].active) { slot = i; break; }
  }
  if (slot == -1) return;

  bool putOnLog = random(0, 2) == 0;

  int tries = 0;
  while (tries < 20) {
    int laneIdx = random(0, TOTAL_LANES);
    if (lanes[laneIdx].isLog == putOnLog) {
      fireflies[slot].active    = true;
      fireflies[slot].onLog     = putOnLog;
      fireflies[slot].laneIndex = laneIdx;

      if (putOnLog) {
        fireflies[slot].offsetInLog = random(0, lanes[laneIdx].len);
      } else {
        fireflies[slot].x = random(0, MATRIX_W);
      }
      return;
    }
    tries++;
  }
}

void updateFireflies() {
  for (int i = 0; i < MAX_FIREFLIES; i++) {
    if (!fireflies[i].active) continue;
  }
}

int fireflyScreenX(Firefly &f) {
  if (f.onLog) {
    int laneIdx = f.laneIndex;
    return ((lanes[laneIdx].pos + f.offsetInLog) % MATRIX_W + MATRIX_W) % MATRIX_W;
  } else {
    return f.x;
  }
}

void drawFireflies() {
  unsigned long t = millis();
  for (int i = 0; i < MAX_FIREFLIES; i++) {
    if (!fireflies[i].active) continue;

    int x = fireflyScreenX(fireflies[i]);
    int y = lanes[fireflies[i].laneIndex].row;

    float phase = (t / (float)(FIREFLY_PULSE_SPEED * 10)) + i * 1.7f;
    float pulse = (sinf(phase) + 1.0f) / 2.0f;
    uint8_t brightness = 60 + (uint8_t)(pulse * 195);

    CRGB c = COL_FIREFLY;
    c.nscale8_video(brightness);
    setPixel(x, y, c);
  }
}

void checkFireflyCollision() {
  if (goalsUnlocked) return;

  for (int i = 0; i < MAX_FIREFLIES; i++) {
    if (!fireflies[i].active) continue;

    int x = fireflyScreenX(fireflies[i]);
    int y = lanes[fireflies[i].laneIndex].row;

    if (frogX == x && frogY == y) {
      fireflies[i].active = false;
      firefliesCollectedThisLevel++;

      Serial.print("Glühwürmchen eingesammelt: ");
      Serial.print(firefliesCollectedThisLevel);
      Serial.print(" / ");
      Serial.println(firefliesNeeded());

      if (firefliesCollectedThisLevel >= firefliesNeeded()) {
        goalsUnlocked = true;
        for (int j = 0; j < MAX_FIREFLIES; j++) fireflies[j].active = false;
        Serial.println("Zielbuchten freigeschaltet!");
      }
    }
  }
}

// ── Rendering ────────────────────────────────────────────
void drawHUD() {
  for (int i = 0; i < lives; i++)
    setPixel(i, ROW_START, CRGB(0, 255, 100));
  for (int i = 0; i < level && i < 8; i++)
    setPixel(MATRIX_W - 1 - i, ROW_START, COL_GOAL);
}

void drawFrame() {
  FastLED.clear();

  // Zielzeile
  for (int x = 0; x < MATRIX_W; x++)
    setPixel(x, ROW_GOAL, CRGB(0, 30, 0));
  for (int i = 0; i < NUM_GOALS; i++) {
    if (!goalReached[i]) {
      if (goalsUnlocked) {
        setPixel(goalX[i]-1, ROW_GOAL, COL_GOAL);
        setPixel(goalX[i],   ROW_GOAL, COL_GOAL);
        setPixel(goalX[i]+1, ROW_GOAL, COL_GOAL);
        setPixel(goalX[i],   ROW_GOAL, COL_FLY);
      } else {
        setPixel(goalX[i], ROW_GOAL, CRGB(60, 60, 20));
      }
    } else {
      setPixel(goalX[i], ROW_GOAL, COL_FROG);
    }
  }

  // Wasserzone
  for (int y = ROW_WATER_TOP; y <= ROW_WATER_BOT; y++)
    for (int x = 0; x < MATRIX_W; x++)
      setPixel(x, y, COL_WATER);

  // Sicherheitszone
  for (int x = 0; x < MATRIX_W; x++)
    setPixel(x, ROW_SAFE_MID, COL_SAFE);

  // Straße
  for (int y = ROW_ROAD_TOP; y <= ROW_ROAD_BOT; y++)
    for (int x = 0; x < MATRIX_W; x++)
      setPixel(x, y, COL_ROAD);

  // Trennlinie + Startzeile
  for (int x = 0; x < MATRIX_W; x++) {
    setPixel(x, 14,        CRGB(20, 20, 20));
    setPixel(x, ROW_START, COL_SAFE);
  }

  // Logs
  for (int i = 0; i < TOTAL_LANES; i++) {
    if (!lanes[i].isLog) continue;
    for (int l = 0; l < lanes[i].len; l++)
      setPixel((lanes[i].pos + l) % MATRIX_W, lanes[i].row, COL_LOG);
  }

  // Autos
  for (int i = 0; i < TOTAL_LANES; i++) {
    if (lanes[i].isLog) continue;
    for (int l = 0; l < lanes[i].len; l++) {
      setPixel((lanes[i].pos + l) % MATRIX_W, lanes[i].row, COL_CAR);
      if (lanes[i].hasSecondCar)
        setPixel((lanes[i].pos2 + l) % MATRIX_W, lanes[i].row, COL_CAR);
    }
  }

  // Glühwürmchen
  drawFireflies();

  drawHUD();
  setPixel(frogX, frogY, COL_FROG);
}

// ── Startbildschirm ──────────────────────────────────────
void showStartScreen() {
  FastLED.clear();

  for (int y = 0; y < MATRIX_H; y++) {
    for (int x = 0; x < MATRIX_W; x++) {
      uint32_t c = titleBitmap[y][x];
      setPixel(x, y, CRGB((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF));
    }
  }

  FastLED.show();
  Serial.println("Startbildschirm – beliebige Taste drücken");
}

// ── Game Over / Score-Screen ─────────────────────────────
void showGameOver() {
  FastLED.clear();

  CRGB borderCol = CRGB(0, 60, 0);
  CRGB titleCol  = CRGB(0, 255, 80);
  CRGB barBg     = CRGB(0, 30, 0);
  CRGB barFg     = CRGB(80, 255, 80);
  CRGB flyCol    = COL_FLY;

  // Rahmen
  for (int x = 0; x < MATRIX_W; x++) {
    setPixel(x, 0,  borderCol);
    setPixel(x, 15, borderCol);
  }
  for (int y = 0; y < MATRIX_H; y++) {
    setPixel(0,  y, borderCol);
    setPixel(15, y, borderCol);
  }

  // Trauriger Frosch
  CRGB frogSad = CRGB(0, 150, 40);
  for (int x = 6; x <= 9; x++) setPixel(x, 2, frogSad);
  setPixel(6, 3, frogSad); setPixel(9, 3, frogSad);
  setPixel(7, 2, CRGB(0,0,0));
  setPixel(8, 2, CRGB(0,0,0));
  for (int x = 6; x <= 9; x++) setPixel(x, 4, frogSad);

  // Trennlinie
  for (int x = 2; x < 14; x++) setPixel(x, 6, CRGB(0,80,0));

  // Level-Balken
  int levelBarLen = min(level, 14);
  for (int x = 0; x < 14; x++) {
    setPixel(1 + x, 8, (x < levelBarLen) ? barFg : barBg);
  }
  setPixel(0, 8, titleCol);

  // Fliegen-Punkte
  int flies = totalFliesCaught;
  int shown = min(flies, 14);
  for (int x = 0; x < 14; x++) {
    if (x < shown) {
      setPixel(1 + x, 10, flyCol);
    } else {
      setPixel(1 + x, 10, barBg);
    }
  }
  setPixel(0, 10, CRGB(255,200,0));

  // Deko
  for (int x = 2; x < 14; x += 3)
    setPixel(x, 13, CRGB(0,90,0));

  FastLED.show();
  Serial.print("Game Over – Level: "); Serial.print(level);
  Serial.print("  Fliegen: ");         Serial.println(totalFliesCaught);
}

// ── Matrix-Hilfsfunktionen ───────────────────────────────
void setPixel(int x, int y, CRGB color) {
  if (x < 0 || x >= MATRIX_W || y < 0 || y >= MATRIX_H) return;
  leds[olb_xy((uint8_t)x, (uint8_t)y)] = color;
}

} // namespace game_Frog


// ============================================================================
// Kreuzfeuer - namespace game_Kreuzfeuer
// ============================================================================
namespace game_Kreuzfeuer {

// Name: KREUZFEUER
/*  ============================================================================
    Board / Treiber: "NodeMCU 1.0 (ESP-12E Module)"
    ----------------------------------------------------------------------------
    openLUXbox - KREUZFEUER v0.9
    Kooperatives Schiffe-Versenken fuer 4 Spieler
    ESP8266 (D1 Mini) + WS2812B 16x16 + 4 Taster
    Benoetigte Bibliothek: FastLED
    Autor: freaky-m0 & Claude
    ============================================================================ */

/* ---------------------------------------------------------------------------
   INCLUDES
   --------------------------------------------------------------------------- */

/* ---------------------------------------------------------------------------
   DEFINES / KONSTANTEN
   --------------------------------------------------------------------------- */

/* --- Display / System --- */
static const auto OLB_LED_PIN = D4;
static const auto OLB_MATRIX_W = 16;
static const auto OLB_MATRIX_H = 16;
static const auto OLB_NUM_LEDS = 256;
static const auto OLB_BRIGHTNESS = 51;
static const auto OLB_FRAME_MS = 33;
static const auto OLB_SERIAL_BAUD = 115200;

/* --- Spielfeld --- */
static const auto OLB_SEA_MIN = 1;
static const auto OLB_SEA_MAX = 14;
static const auto OLB_SEA_SIZE = 14;

/* --- Taster (GPIO) --- */
static const auto OLB_BTN_GREEN = 4;
static const auto OLB_BTN_YELLOW = 14;
static const auto OLB_BTN_WHITE = 5;
static const auto OLB_BTN_BLUE = 12;
static const auto OLB_DEBOUNCE_MS = 30;
static const auto OLB_SEED_PIN = A0;

/* --- Geschuetze --- */
static const auto OLB_CANNON_STEP_MS_BASE = 200;
static const auto OLB_CANNON_STEP_DEC = 20;
static const auto OLB_CANNON_STEP_MIN = 90;
static const auto OLB_RELOAD_MS = 600;

/* --- Torpedos --- */
static const auto OLB_TORPEDO_STEP_MS = 45;
static const auto OLB_MAX_TORPEDOS = 4;

/* --- Flotte --- */
static const auto OLB_MAX_SHIPS = 8;
static const auto OLB_MAX_SHIP_LEN = 5;
static const auto OLB_PLACE_TRIES = 200;
static const auto OLB_PLACE_RESTARTS = 20;

/* --- Effekte --- */
static const auto OLB_MAX_FX = 6;
static const auto OLB_FX_HIT_MS = 180;
static const auto OLB_FX_SINK_MS = 700;
static const auto OLB_SONAR_TRIGGER = 8;
static const auto OLB_SONAR_MS = 900;

/* --- Bildschirme --- */
static const auto OLB_WAVECLEAR_MS = 5000;
static const auto OLB_GAMEOVER_LOCK_MS = 1500;
static const auto OLB_GAMEOVER_REVEAL_MS = 6000;
static const auto OLB_HOLD_START_MS = 1500;
static const auto OLB_TITLE_WAVE_MS = 200;
static const auto OLB_STARTFLASH_MS = 600;

/* --- Zellzustaende --- */
static const auto OLB_FOG = 0;
static const auto OLB_WATER = 1;
static const auto OLB_HIT = 2;
static const auto OLB_SUNK = 3;

/* --- Kanten --- */
static const auto OLB_EDGE_LEFT = 0;
static const auto OLB_EDGE_RIGHT = 1;
static const auto OLB_EDGE_TOP = 2;
static const auto OLB_EDGE_BOTTOM = 3;

/* --- Spielzustaende --- */
static const auto OLB_STATE_TITLE = 0;
static const auto OLB_STATE_PLAY = 1;
static const auto OLB_STATE_WAVECLEAR = 2;
static const auto OLB_STATE_GAMEOVER = 3;

/* --- FX-Typen --- */
static const auto OLB_FX_HIT_TYPE = 0;
static const auto OLB_FX_WRECK_TYPE = 1;

/* --- Farben --- */
const CRGB OLB_COL_FOG      = CRGB(0, 0, 12);
const CRGB OLB_COL_WATER    = CRGB(0, 60, 90);
const CRGB OLB_COL_HIT      = CRGB(255, 30, 0);
const CRGB OLB_COL_SUNK     = CRGB(90, 35, 0);
const CRGB OLB_COL_YELLOW   = CRGB(255, 190, 0);
const CRGB OLB_COL_GREEN    = CRGB(0, 255, 40);
const CRGB OLB_COL_WHITE    = CRGB(255, 255, 255);
const CRGB OLB_COL_BLUE     = CRGB(0, 80, 255);
const CRGB OLB_COL_WRECKFX  = CRGB(120, 120, 120);
const CRGB OLB_COL_REVEAL   = CRGB(160, 160, 0);
const CRGB OLB_COL_AMMO_OK  = CRGB(0, 120, 20);
const CRGB OLB_COL_AMMO_MID = CRGB(140, 100, 0);
const CRGB OLB_COL_AMMO_LOW = CRGB(160, 0, 0);

/* --- Titelbild-Palette --- */
const CRGB OLB_COL_HULL     = CRGB(255, 255, 255);
const CRGB OLB_COL_SAIL     = CRGB(0, 180, 200);
const CRGB OLB_COL_MAST     = CRGB(90, 90, 90);
const CRGB OLB_COL_FLAG     = CRGB(255, 0, 0);
const CRGB OLB_COL_WAVE     = CRGB(0, 40, 120);

/* --- Bilddaten (14x14, logisch: Index 0 = oben links) --- */
const char OLB_FRAME_TITLE[OLB_SEA_SIZE][OLB_SEA_SIZE + 1] PROGMEM = {
  "..............",
  "......R.......",
  "......RR......",
  "......M.......",
  "...SSSMSSS....",
  "..SSSSMSSSS...",
  "......M.......",
  ".HHHHHHHHHHHH.",
  "..HHHHHHHHHH..",
  "...HHHHHHHH...",
  "..............",
  "WW.WWWW.WWWW.W",
  ".WWWW.WWWW.WWW",
  "WWW.WWWW.WWWW."
};
static const auto OLB_TITLE_WAVE_ROW0 = 11;

const char OLB_FRAME_GAMEOVER[OLB_SEA_SIZE][OLB_SEA_SIZE + 1] PROGMEM = {
  "..............",
  ".X..........X.",
  "..X........X..",
  "...X......X...",
  "....X....X....",
  ".....X..X.....",
  "......XX......",
  "......XX......",
  ".....X..X.....",
  "....X....X....",
  "...X......X...",
  "..X........X..",
  ".X..........X.",
  ".............."
};

const char OLB_FRAME_CLEAR[OLB_SEA_SIZE][OLB_SEA_SIZE + 1] PROGMEM = {
  "..............",
  "..............",
  "............X.",
  "...........XX.",
  "..........XX..",
  ".........XX...",
  "...X....XX....",
  "...XX..XX.....",
  "....XXXX......",
  ".....XX.......",
  "..............",
  "..............",
  "..............",
  ".............."
};

/* --- Flottenaufstellung pro Welle (0 = kein Schiff) --- */
static const auto OLB_WAVE_TABLE_LEN = 5;
const uint8_t OLB_WAVE_FLEETS[OLB_WAVE_TABLE_LEN][OLB_MAX_SHIPS] = {
  {5, 4, 3, 3, 2, 0, 0, 0},
  {5, 4, 4, 3, 3, 2, 0, 0},
  {5, 5, 4, 3, 3, 2, 2, 0},
  {5, 5, 4, 4, 3, 3, 2, 2},
  {5, 5, 5, 4, 4, 3, 3, 2}
};

/* --- Munition ---
   munition = zellen * OLB_AMMO_PER_CELL + OLB_AMMO_BASE
              - (welle - 1) * OLB_AMMO_WAVE_DEC
   Untergrenze: zellen + OLB_AMMO_MIN_EXTRA
   Da fuer jede Schiffszelle zwingend ein Treffer noetig ist, entspricht
   (munition - zellen) der Zahl der erlaubten Fehlschuesse. Das ist der
   eigentliche Schwierigkeitsregler. */
static const auto OLB_AMMO_PER_CELL = 2;
static const auto OLB_AMMO_BASE = 10;
static const auto OLB_AMMO_WAVE_DEC = 2;
static const auto OLB_AMMO_MIN_EXTRA = 12;

/* --- Punkte --- */
static const auto OLB_SCORE_HIT = 10;
static const auto OLB_SCORE_SUNK = 50;
static const auto OLB_SCORE_WAVE = 25;
static const auto OLB_SCORE_AMMO_LEFT = 2;

/* ---------------------------------------------------------------------------
   STRUCTS
   --------------------------------------------------------------------------- */
struct OlbShip {
  uint8_t  x, y;
  uint8_t  len;
  bool     horiz;
  uint8_t  hits;
  bool     sunk;
  uint32_t sinkStartMs;
};

struct OlbCannon {
  uint8_t  pin;
  uint8_t  edge;
  uint8_t  pos;
  int8_t   dir;
  uint32_t lastStepMs;
  uint32_t reloadUntilMs;
  bool     lastLevel;        /* true = gedrueckt */
  uint32_t lastEdgeMs;
  uint32_t pressedSinceMs;
  bool     ready;
  CRGB     color;
};

struct OlbTorpedo {
  bool     active;
  int8_t   x, y;
  int8_t   dx, dy;
  uint32_t lastStepMs;
  uint8_t  owner;
};

struct OlbFx {
  bool     active;
  uint8_t  x, y;
  uint8_t  type;
  uint32_t startMs;
};

/* ---------------------------------------------------------------------------
   PROTOTYPEN
   --------------------------------------------------------------------------- */
void     olb_setPixel(int16_t x, int16_t y, CRGB color);
bool     olb_inSea(int16_t x, int16_t y);
CRGB     olb_scale(CRGB c, uint8_t s);

void     olb_initCannons();
void     olb_readInputs(uint32_t now);

void     olb_startGame(uint32_t now);
void     olb_startWave(uint32_t now);
void     olb_resetBoard();
bool     olb_placeFleet();
bool     olb_canPlace(uint8_t x, uint8_t y, uint8_t len, bool horiz);
void     olb_writeShip(uint8_t index);
void     olb_fallbackFleet();

void     olb_updateTitle(uint32_t now);
void     olb_updatePlay(uint32_t now);
void     olb_updateWaveClear(uint32_t now);
void     olb_updateGameOver(uint32_t now);

void     olb_updateCannons(uint32_t now);
void     olb_fire(uint8_t player, uint32_t now);
void     olb_updateTorpedos(uint32_t now);
void     olb_resolveCell(uint8_t t, uint32_t now);
void     olb_sinkShip(uint8_t index, uint32_t now);
void     olb_spawnFx(uint8_t x, uint8_t y, uint8_t type, uint32_t now);
void     olb_triggerSonar(uint32_t now);

void     olb_render(uint32_t now);
void     olb_drawTitle(uint32_t now);
void     olb_drawSea();
void     olb_drawSinkFx(uint32_t now);
void     olb_drawSonar(uint32_t now);
void     olb_drawFx(uint32_t now);
void     olb_drawTorpedos();
void     olb_drawCannons(uint32_t now);
void     olb_drawAmmoCorners(uint32_t now);
void     olb_drawWaveClear(uint32_t now);
void     olb_drawGameOver(uint32_t now);
void     olb_drawSymbolFrame(const char frame[][OLB_SEA_SIZE + 1], CRGB color);

uint8_t  olb_shipsRemaining();
bool     olb_torpedosActive();
uint16_t olb_cannonStepMs();
void     olb_logStats();

/* ---------------------------------------------------------------------------
   GLOBALE VARIABLEN
   --------------------------------------------------------------------------- */

uint8_t    olb_state[OLB_MATRIX_H][OLB_MATRIX_W];   /* Sichtbarkeit */
uint8_t    olb_ship[OLB_MATRIX_H][OLB_MATRIX_W];    /* Schiffsindex + 1 */

OlbShip    olb_ships[OLB_MAX_SHIPS];
uint8_t    olb_shipCount = 0;

OlbCannon  olb_cannons[4];
OlbTorpedo olb_torpedos[OLB_MAX_TORPEDOS];
OlbFx      olb_fx[OLB_MAX_FX];

bool       olb_pressEvent[4];

uint8_t    olb_gameState   = OLB_STATE_TITLE;
uint8_t    olb_wave        = 1;
int16_t    olb_ammo        = 0;
int16_t    olb_ammoStart   = 0;
uint32_t   olb_score       = 0;
uint16_t   olb_shotsFired  = 0;
uint16_t   olb_shotsHit    = 0;
uint8_t    olb_dryShots    = 0;

uint32_t   olb_lastFrameMs   = 0;
uint32_t   olb_lastBeatMs    = 0;
uint16_t   olb_frameCounter  = 0;
uint32_t   olb_stateStartMs  = 0;
uint32_t   olb_titleScrollMs = 0;
uint8_t    olb_titleScroll   = 0;
uint32_t   olb_startFlashMs  = 0;
bool       olb_startPending  = false;

int8_t     olb_sonarX = -1;
int8_t     olb_sonarY = -1;
uint32_t   olb_sonarStartMs = 0;

/* ---------------------------------------------------------------------------
   SETUP
   --------------------------------------------------------------------------- */
void setupGame() {
  Serial.begin(OLB_SERIAL_BAUD);
  Serial.println();
  Serial.println(F("[BOOT] openLUXbox KREUZFEUER v1.0"));

  pinMode(OLB_BTN_GREEN,  INPUT_PULLUP);
  pinMode(OLB_BTN_YELLOW, INPUT_PULLUP);
  pinMode(OLB_BTN_WHITE,  INPUT_PULLUP);
  pinMode(OLB_BTN_BLUE,   INPUT_PULLUP);

  FastLED.setBrightness(OLB_BRIGHTNESS);
  FastLED.clear(true);

  uint32_t seed = ((uint32_t)analogRead(OLB_SEED_PIN) << 16) ^ micros();
  randomSeed(seed);
  Serial.print(F("[SEED] "));
  Serial.println(seed);

  olb_initCannons();
  olb_resetBoard();

  olb_wave        = 1;
  olb_ammo        = 0;
  olb_ammoStart   = 0;
  olb_score       = 0;
  olb_shotsFired  = 0;
  olb_shotsHit    = 0;
  olb_dryShots    = 0;
  olb_sonarX      = -1;
  olb_sonarY      = -1;
  olb_sonarStartMs = 0;
  olb_titleScroll = 0;
  olb_titleScrollMs = millis();
  olb_startPending = false;
  olb_startFlashMs = 0;
  olb_frameCounter = 0;
  olb_lastFrameMs = millis();
  olb_lastBeatMs = millis();
  for (uint8_t i = 0; i < 4; i++) olb_pressEvent[i] = false;

  olb_gameState    = OLB_STATE_TITLE;
  olb_stateStartMs = millis();
}

/* ---------------------------------------------------------------------------
   LOOP
   --------------------------------------------------------------------------- */
void loopGame() {
  if (olb_checkReturn()) return;
  yield();
  uint32_t now = millis();

  olb_readInputs(now);

  switch (olb_gameState) {
    case OLB_STATE_TITLE:     olb_updateTitle(now);     break;
    case OLB_STATE_PLAY:      olb_updatePlay(now);      break;
    case OLB_STATE_WAVECLEAR: olb_updateWaveClear(now); break;
    case OLB_STATE_GAMEOVER:  olb_updateGameOver(now);  break;
  }

  if (now - olb_lastFrameMs >= OLB_FRAME_MS) {
    olb_lastFrameMs = now;
    olb_render(now);
    olb_frameCounter++;
  }

  /* Heartbeat: zeigt im Seriellen Monitor, dass die loop() laeuft.
     Zum Abschalten diesen Block auskommentieren. */
  if (now - olb_lastBeatMs >= 2000) {
    olb_lastBeatMs = now;
    Serial.print(F("[BEAT] state="));
    Serial.print(olb_gameState);
    Serial.print(F(" frames/2s="));
    Serial.print(olb_frameCounter);
    Serial.print(F(" heap="));
    Serial.println(ESP.getFreeHeap());
    olb_frameCounter = 0;
  }
}

/* ===========================================================================
   HILFSFUNKTIONEN / MAPPING
   =========================================================================== */

/* Serpentinen-Mapping laut TSD: Startpunkt oben rechts.
   Gerade Zeilen rechts->links, ungerade Zeilen links->rechts. */
void olb_setPixel(int16_t x, int16_t y, CRGB color) {
  if (x < 0 || x >= OLB_MATRIX_W || y < 0 || y >= OLB_MATRIX_H) {
    return;
  }
  leds[olb_xy((uint8_t)x, (uint8_t)y)] = color;
}

bool olb_inSea(int16_t x, int16_t y) {
  return (x >= OLB_SEA_MIN && x <= OLB_SEA_MAX &&
          y >= OLB_SEA_MIN && y <= OLB_SEA_MAX);
}

CRGB olb_scale(CRGB c, uint8_t s) {
  CRGB out = c;
  out.nscale8(s);
  return out;
}

uint16_t olb_cannonStepMs() {
  int16_t step = (int16_t)OLB_CANNON_STEP_MS_BASE - (int16_t)(olb_wave - 1) * OLB_CANNON_STEP_DEC;
  if (step < OLB_CANNON_STEP_MIN) {
    step = OLB_CANNON_STEP_MIN;
  }
  return (uint16_t)step;
}

/* ===========================================================================
   EINGABEN
   =========================================================================== */
/* ---------------------------------------------------------------------------
   Zuordnung Spieler -> Kante.
   Nur diese vier edge-Zuweisungen bestimmen, wo ein Spieler sitzt. Schuss-
   richtung, Rendering und Bereitschaftsanzeige leiten sich daraus ab. Zum
   Drehen des Aufbaus genuegt es, die Kanten hier zu tauschen:
     LEFT <-> RIGHT   und   TOP <-> BOTTOM
   --------------------------------------------------------------------------- */
void olb_initCannons() {
  olb_cannons[0].pin  = OLB_BTN_GREEN;
  olb_cannons[0].edge = OLB_EDGE_RIGHT;
  olb_cannons[0].pos  = 1;
  olb_cannons[0].dir  = 1;
  olb_cannons[0].color = OLB_COL_GREEN;

  olb_cannons[1].pin  = OLB_BTN_YELLOW;
  olb_cannons[1].edge = OLB_EDGE_LEFT;
  olb_cannons[1].pos  = 14;
  olb_cannons[1].dir  = -1;
  olb_cannons[1].color = OLB_COL_YELLOW;

  olb_cannons[2].pin  = OLB_BTN_WHITE;
  olb_cannons[2].edge = OLB_EDGE_BOTTOM;
  olb_cannons[2].pos  = 5;
  olb_cannons[2].dir  = 1;
  olb_cannons[2].color = OLB_COL_WHITE;

  olb_cannons[3].pin  = OLB_BTN_BLUE;
  olb_cannons[3].edge = OLB_EDGE_TOP;
  olb_cannons[3].pos  = 10;
  olb_cannons[3].dir  = -1;
  olb_cannons[3].color = OLB_COL_BLUE;

  for (uint8_t i = 0; i < 4; i++) {
    olb_cannons[i].lastStepMs     = 0;
    olb_cannons[i].reloadUntilMs  = 0;
    olb_cannons[i].lastLevel      = false;
    olb_cannons[i].lastEdgeMs     = 0;
    olb_cannons[i].pressedSinceMs = 0;
    olb_cannons[i].ready          = false;
  }
}

/* Flankenauswertung HIGH->LOW mit 30ms Entprellung laut TSD. */
void olb_readInputs(uint32_t now) {
  for (uint8_t i = 0; i < 4; i++) {
    olb_pressEvent[i] = false;

    bool level = (digitalRead(olb_cannons[i].pin) == LOW);

    if (level != olb_cannons[i].lastLevel) {
      if (now - olb_cannons[i].lastEdgeMs >= OLB_DEBOUNCE_MS) {
        olb_cannons[i].lastEdgeMs = now;
        olb_cannons[i].lastLevel  = level;
        if (level) {
          olb_cannons[i].pressedSinceMs = now;
          olb_pressEvent[i] = true;
        }
      }
    }
  }
}

/* ===========================================================================
   SPIELAUFBAU
   =========================================================================== */
void olb_resetBoard() {
  for (uint8_t y = 0; y < OLB_MATRIX_H; y++) {
    for (uint8_t x = 0; x < OLB_MATRIX_W; x++) {
      olb_state[y][x] = OLB_FOG;
      olb_ship[y][x]  = 0;
    }
  }
  for (uint8_t i = 0; i < OLB_MAX_TORPEDOS; i++) {
    olb_torpedos[i].active = false;
  }
  for (uint8_t i = 0; i < OLB_MAX_FX; i++) {
    olb_fx[i].active = false;
  }
  olb_sonarX = -1;
  olb_sonarY = -1;
}

void olb_startGame(uint32_t now) {
  olb_wave       = 1;
  olb_score      = 0;
  olb_shotsFired = 0;
  olb_shotsHit   = 0;
  olb_startWave(now);
}

void olb_startWave(uint32_t now) {
  olb_resetBoard();

  uint8_t table = olb_wave;
  if (table > OLB_WAVE_TABLE_LEN) {
    table = OLB_WAVE_TABLE_LEN;
  }

  olb_shipCount = 0;
  uint8_t cells = 0;
  for (uint8_t i = 0; i < OLB_MAX_SHIPS; i++) {
    uint8_t len = OLB_WAVE_FLEETS[table - 1][i];
    if (len == 0) {
      continue;
    }
    olb_ships[olb_shipCount].len         = len;
    olb_ships[olb_shipCount].hits        = 0;
    olb_ships[olb_shipCount].sunk        = false;
    olb_ships[olb_shipCount].sinkStartMs = 0;
    olb_shipCount++;
    cells += len;
  }

  if (!olb_placeFleet()) {
    Serial.println(F("[WARN] Zufallsplatzierung fehlgeschlagen - Fallback"));
    olb_fallbackFleet();
  }

  int16_t ammo = (int16_t)cells * OLB_AMMO_PER_CELL + OLB_AMMO_BASE
                 - (int16_t)(olb_wave - 1) * OLB_AMMO_WAVE_DEC;
  int16_t ammoMin = (int16_t)cells + OLB_AMMO_MIN_EXTRA;
  if (ammo < ammoMin) {
    ammo = ammoMin;
  }
  olb_ammo      = ammo;
  olb_ammoStart = ammo;
  olb_dryShots  = 0;

  for (uint8_t i = 0; i < 4; i++) {
    olb_cannons[i].reloadUntilMs = 0;
    olb_cannons[i].lastStepMs    = now;
  }

  olb_gameState    = OLB_STATE_PLAY;
  olb_stateStartMs = now;

  Serial.print(F("[WAVE] "));
  Serial.print(olb_wave);
  Serial.print(F(" | Schiffe: "));
  Serial.print(olb_shipCount);
  Serial.print(F(" | Zellen: "));
  Serial.print(cells);
  Serial.print(F(" | Munition: "));
  Serial.print(olb_ammo);
  Serial.print(F(" | Fehlschuesse frei: "));
  Serial.println(olb_ammo - (int16_t)cells);

  for (uint8_t i = 0; i < olb_shipCount; i++) {
    Serial.print(F("[SHIP] #"));
    Serial.print(i);
    Serial.print(F(" len="));
    Serial.print(olb_ships[i].len);
    Serial.print(F(" pos=("));
    Serial.print(olb_ships[i].x);
    Serial.print(F(","));
    Serial.print(olb_ships[i].y);
    Serial.print(F(") "));
    Serial.println(olb_ships[i].horiz ? F("horiz") : F("vert"));
  }
}

bool olb_canPlace(uint8_t x, uint8_t y, uint8_t len, bool horiz) {
  for (uint8_t i = 0; i < len; i++) {
    int16_t cx = horiz ? (int16_t)x + i : (int16_t)x;
    int16_t cy = horiz ? (int16_t)y     : (int16_t)y + i;

    if (!olb_inSea(cx, cy)) {
      return false;
    }
    /* 8er-Nachbarschaft inklusive der Zelle selbst muss frei sein */
    for (int8_t dy = -1; dy <= 1; dy++) {
      for (int8_t dx = -1; dx <= 1; dx++) {
        int16_t nx = cx + dx;
        int16_t ny = cy + dy;
        if (!olb_inSea(nx, ny)) {
          continue;
        }
        if (olb_ship[ny][nx] != 0) {
          return false;
        }
      }
    }
  }
  return true;
}

void olb_writeShip(uint8_t index) {
  OlbShip *s = &olb_ships[index];
  for (uint8_t i = 0; i < s->len; i++) {
    uint8_t cx = s->horiz ? s->x + i : s->x;
    uint8_t cy = s->horiz ? s->y     : s->y + i;
    olb_ship[cy][cx] = index + 1;
  }
}

bool olb_placeFleet() {
  for (uint8_t restart = 0; restart < OLB_PLACE_RESTARTS; restart++) {

    for (uint8_t y = 0; y < OLB_MATRIX_H; y++) {
      for (uint8_t x = 0; x < OLB_MATRIX_W; x++) {
        olb_ship[y][x] = 0;
      }
    }

    bool allPlaced = true;

    for (uint8_t i = 0; i < olb_shipCount; i++) {
      bool placed = false;
      uint8_t len = olb_ships[i].len;

      for (uint16_t t = 0; t < OLB_PLACE_TRIES; t++) {
        bool    horiz = (random(2) == 0);
        uint8_t maxX  = horiz ? (OLB_SEA_MAX - len + 1) : OLB_SEA_MAX;
        uint8_t maxY  = horiz ? OLB_SEA_MAX : (OLB_SEA_MAX - len + 1);
        uint8_t x = (uint8_t)random(OLB_SEA_MIN, maxX + 1);
        uint8_t y = (uint8_t)random(OLB_SEA_MIN, maxY + 1);

        if (olb_canPlace(x, y, len, horiz)) {
          olb_ships[i].x     = x;
          olb_ships[i].y     = y;
          olb_ships[i].horiz = horiz;
          olb_writeShip(i);
          placed = true;
          break;
        }
      }

      if (!placed) {
        allPlaced = false;
        break;
      }
    }

    if (allPlaced) {
      return true;
    }
  }
  return false;
}

/* Deterministisches Regal-Layout als letzte Rueckfallebene.
   Zeilen 1,3,5,...,13 - dadurch immer mindestens 1 Zelle Abstand. */
void olb_fallbackFleet() {
  for (uint8_t y = 0; y < OLB_MATRIX_H; y++) {
    for (uint8_t x = 0; x < OLB_MATRIX_W; x++) {
      olb_ship[y][x] = 0;
    }
  }

  uint8_t cx = OLB_SEA_MIN;
  uint8_t cy = OLB_SEA_MIN;

  for (uint8_t i = 0; i < olb_shipCount; i++) {
    uint8_t len = olb_ships[i].len;
    if (cx + len - 1 > OLB_SEA_MAX) {
      cy += 2;
      cx = OLB_SEA_MIN;
    }
    if (cy > OLB_SEA_MAX) {
      cy = OLB_SEA_MIN;   /* Notbremse, sollte nie eintreten */
    }
    olb_ships[i].x     = cx;
    olb_ships[i].y     = cy;
    olb_ships[i].horiz = true;
    olb_writeShip(i);
    cx += len + 1;
  }
}

/* ===========================================================================
   ZUSTAND: TITEL
   =========================================================================== */
void olb_updateTitle(uint32_t now) {

  if (now - olb_titleScrollMs >= OLB_TITLE_WAVE_MS) {
    olb_titleScrollMs = now;
    olb_titleScroll   = (olb_titleScroll + 1) % OLB_SEA_SIZE;
  }

  if (olb_startPending) {
    if (now - olb_startFlashMs >= OLB_STARTFLASH_MS) {
      olb_startPending = false;
      for (uint8_t i = 0; i < 4; i++) {
        olb_cannons[i].ready = false;
      }
      olb_startGame(now);
    }
    return;
  }

  /* Bereitschaft umschalten */
  for (uint8_t i = 0; i < 4; i++) {
    if (olb_pressEvent[i]) {
      olb_cannons[i].ready = !olb_cannons[i].ready;
      Serial.print(F("[RDY ] Spieler "));
      Serial.print(i);
      Serial.println(olb_cannons[i].ready ? F(" bereit") : F(" nicht bereit"));
    }
  }

  /* Sofortstart durch Halten (einzige erlaubte Halte-Auswertung) */
  for (uint8_t i = 0; i < 4; i++) {
    if (olb_cannons[i].lastLevel &&
        (now - olb_cannons[i].pressedSinceMs >= OLB_HOLD_START_MS)) {
      olb_startPending = true;
      olb_startFlashMs = now;
      Serial.println(F("[STRT] Sofortstart (Halten)"));
      return;
    }
  }

  bool allReady = true;
  for (uint8_t i = 0; i < 4; i++) {
    if (!olb_cannons[i].ready) {
      allReady = false;
    }
  }
  if (allReady) {
    olb_startPending = true;
    olb_startFlashMs = now;
    Serial.println(F("[STRT] Alle vier bereit"));
  }
}

/* ===========================================================================
   ZUSTAND: SPIEL
   =========================================================================== */
void olb_updatePlay(uint32_t now) {

  olb_updateCannons(now);

  for (uint8_t i = 0; i < 4; i++) {
    if (olb_pressEvent[i]) {
      olb_fire(i, now);
    }
  }

  olb_updateTorpedos(now);

  if (olb_dryShots >= OLB_SONAR_TRIGGER) {
    olb_triggerSonar(now);
  }

  if (olb_shipsRemaining() == 0) {
    /* Sink-Animation des letzten Schiffs noch abwarten */
    bool animRunning = false;
    for (uint8_t i = 0; i < olb_shipCount; i++) {
      if (olb_ships[i].sinkStartMs != 0 &&
          now - olb_ships[i].sinkStartMs < OLB_FX_SINK_MS) {
        animRunning = true;
      }
    }
    if (!animRunning) {
      olb_score += (uint32_t)OLB_SCORE_WAVE * olb_wave;
      olb_score += (uint32_t)olb_ammo * OLB_SCORE_AMMO_LEFT;
      Serial.print(F("[WAVE] geschafft | Restmunition "));
      Serial.print(olb_ammo);
      Serial.print(F(" | Punkte: "));
      Serial.println(olb_score);
      olb_gameState    = OLB_STATE_WAVECLEAR;
      olb_stateStartMs = now;
    }
    return;
  }

  if (olb_ammo <= 0 && !olb_torpedosActive()) {
    Serial.println(F("[OVER] Munition erschoepft"));
    olb_logStats();
    olb_gameState    = OLB_STATE_GAMEOVER;
    olb_stateStartMs = now;
  }
}

void olb_updateCannons(uint32_t now) {
  uint16_t step = olb_cannonStepMs();

  for (uint8_t i = 0; i < 4; i++) {
    while (now - olb_cannons[i].lastStepMs >= step) {
      olb_cannons[i].lastStepMs += step;

      int8_t next = (int8_t)olb_cannons[i].pos + olb_cannons[i].dir;
      if (next < OLB_SEA_MIN) {
        next = OLB_SEA_MIN + 1;
        olb_cannons[i].dir = 1;
      } else if (next > OLB_SEA_MAX) {
        next = OLB_SEA_MAX - 1;
        olb_cannons[i].dir = -1;
      }
      olb_cannons[i].pos = (uint8_t)next;
    }
  }
}

void olb_fire(uint8_t player, uint32_t now) {
  OlbCannon *c = &olb_cannons[player];

  if (now < c->reloadUntilMs) {
    return;
  }
  if (olb_ammo <= 0) {
    return;
  }
  if (olb_torpedos[player].active) {
    return;
  }

  int8_t sx = 0, sy = 0, dx = 0, dy = 0;
  switch (c->edge) {
    case OLB_EDGE_LEFT:   sx = 0;  sy = c->pos; dx =  1; dy =  0; break;
    case OLB_EDGE_RIGHT:  sx = 15; sy = c->pos; dx = -1; dy =  0; break;
    case OLB_EDGE_TOP:    sx = c->pos; sy = 0;  dx =  0; dy =  1; break;
    case OLB_EDGE_BOTTOM: sx = c->pos; sy = 15; dx =  0; dy = -1; break;
  }

  olb_torpedos[player].active     = true;
  olb_torpedos[player].x          = sx;
  olb_torpedos[player].y          = sy;
  olb_torpedos[player].dx         = dx;
  olb_torpedos[player].dy         = dy;
  olb_torpedos[player].lastStepMs = now;
  olb_torpedos[player].owner      = player;

  c->reloadUntilMs = now + OLB_RELOAD_MS;
  olb_ammo--;
  olb_shotsFired++;

  Serial.print(F("[FIRE] P"));
  Serial.print(player);
  Serial.print(F(" von ("));
  Serial.print(sx);
  Serial.print(F(","));
  Serial.print(sy);
  Serial.print(F(") | Munition: "));
  Serial.println(olb_ammo);
}

void olb_updateTorpedos(uint32_t now) {
  for (uint8_t i = 0; i < OLB_MAX_TORPEDOS; i++) {
    if (!olb_torpedos[i].active) {
      continue;
    }
    while (olb_torpedos[i].active &&
           (now - olb_torpedos[i].lastStepMs >= OLB_TORPEDO_STEP_MS)) {
      olb_torpedos[i].lastStepMs += OLB_TORPEDO_STEP_MS;
      olb_torpedos[i].x += olb_torpedos[i].dx;
      olb_torpedos[i].y += olb_torpedos[i].dy;
      olb_resolveCell(i, now);
    }
  }
}

void olb_resolveCell(uint8_t t, uint32_t now) {
  OlbTorpedo *tp = &olb_torpedos[t];
  int16_t x = tp->x;
  int16_t y = tp->y;

  if (!olb_inSea(x, y)) {
    tp->active = false;
    olb_dryShots++;
    Serial.print(F("[MISS] Bahn frei bis ("));
    Serial.print(x - tp->dx);
    Serial.print(F(","));
    Serial.print(y - tp->dy);
    Serial.println(F(")"));
    return;
  }

  uint8_t st   = olb_state[y][x];
  uint8_t ship = olb_ship[y][x];

  if (st == OLB_HIT) {
    tp->active = false;
    olb_dryShots++;
    olb_spawnFx((uint8_t)x, (uint8_t)y, OLB_FX_WRECK_TYPE, now);
    Serial.print(F("[WRCK] Aufprall auf Wrack ("));
    Serial.print(x);
    Serial.print(F(","));
    Serial.print(y);
    Serial.println(F(") - Schuss verschwendet"));
    return;
  }

  if (ship > 0 && st == OLB_FOG) {
    olb_state[y][x] = OLB_HIT;
    tp->active      = false;
    olb_dryShots    = 0;
    olb_shotsHit++;
    olb_score += OLB_SCORE_HIT;
    olb_spawnFx((uint8_t)x, (uint8_t)y, OLB_FX_HIT_TYPE, now);

    uint8_t index = ship - 1;
    olb_ships[index].hits++;

    Serial.print(F("[HIT ] ("));
    Serial.print(x);
    Serial.print(F(","));
    Serial.print(y);
    Serial.print(F(") Schiff #"));
    Serial.print(index);
    Serial.print(F(" | Trefferstand "));
    Serial.print(olb_ships[index].hits);
    Serial.print(F("/"));
    Serial.println(olb_ships[index].len);

    if (olb_ships[index].hits >= olb_ships[index].len) {
      olb_sinkShip(index, now);
    }
    return;
  }

  /* Wasser oder gesunkenes Wrack: aufdecken und weiterfliegen */
  if (st == OLB_FOG) {
    olb_state[y][x] = OLB_WATER;
  }
}

void olb_sinkShip(uint8_t index, uint32_t now) {
  OlbShip *s = &olb_ships[index];
  s->sunk        = true;
  s->sinkStartMs = now;
  olb_score += OLB_SCORE_SUNK;

  for (uint8_t i = 0; i < s->len; i++) {
    int16_t cx = s->horiz ? (int16_t)s->x + i : (int16_t)s->x;
    int16_t cy = s->horiz ? (int16_t)s->y     : (int16_t)s->y + i;
    olb_state[cy][cx] = OLB_SUNK;

    /* Nachbarzellen freigeben - dort kann regelkonform kein Schiff liegen */
    for (int8_t dy = -1; dy <= 1; dy++) {
      for (int8_t dx = -1; dx <= 1; dx++) {
        int16_t nx = cx + dx;
        int16_t ny = cy + dy;
        if (!olb_inSea(nx, ny)) {
          continue;
        }
        if (olb_state[ny][nx] == OLB_FOG && olb_ship[ny][nx] == 0) {
          olb_state[ny][nx] = OLB_WATER;
        }
      }
    }
  }

  Serial.print(F("[SUNK] Schiff #"));
  Serial.print(index);
  Serial.print(F(" versenkt | Punkte: "));
  Serial.println(olb_score);
}

void olb_spawnFx(uint8_t x, uint8_t y, uint8_t type, uint32_t now) {
  for (uint8_t i = 0; i < OLB_MAX_FX; i++) {
    if (!olb_fx[i].active) {
      olb_fx[i].active  = true;
      olb_fx[i].x       = x;
      olb_fx[i].y       = y;
      olb_fx[i].type    = type;
      olb_fx[i].startMs = now;
      return;
    }
  }
}

void olb_triggerSonar(uint32_t now) {
  uint8_t cx[OLB_MAX_SHIPS * OLB_MAX_SHIP_LEN];
  uint8_t cy[OLB_MAX_SHIPS * OLB_MAX_SHIP_LEN];
  uint8_t count = 0;

  for (uint8_t y = OLB_SEA_MIN; y <= OLB_SEA_MAX; y++) {
    for (uint8_t x = OLB_SEA_MIN; x <= OLB_SEA_MAX; x++) {
      if (olb_ship[y][x] > 0 && olb_state[y][x] == OLB_FOG) {
        if (count < OLB_MAX_SHIPS * OLB_MAX_SHIP_LEN) {
          cx[count] = x;
          cy[count] = y;
          count++;
        }
      }
    }
  }

  olb_dryShots = 0;
  if (count == 0) {
    return;
  }

  uint8_t pick = (uint8_t)random(count);
  olb_sonarX      = cx[pick];
  olb_sonarY      = cy[pick];
  olb_sonarStartMs = now;

  Serial.print(F("[SONR] Hinweis auf ("));
  Serial.print(olb_sonarX);
  Serial.print(F(","));
  Serial.print(olb_sonarY);
  Serial.println(F(")"));
}

/* ===========================================================================
   ZUSTAND: WELLE GESCHAFFT / GAME OVER
   =========================================================================== */
void olb_updateWaveClear(uint32_t now) {
  bool anyPress = false;
  for (uint8_t i = 0; i < 4; i++) {
    if (olb_pressEvent[i]) {
      anyPress = true;
    }
  }

  if (anyPress || (now - olb_stateStartMs >= OLB_WAVECLEAR_MS)) {
    olb_wave++;
    olb_startWave(now);
  }
}

void olb_updateGameOver(uint32_t now) {
  if (now - olb_stateStartMs < OLB_GAMEOVER_LOCK_MS) {
    return;
  }
  for (uint8_t i = 0; i < 4; i++) {
    if (olb_pressEvent[i]) {
      for (uint8_t k = 0; k < 4; k++) {
        olb_cannons[k].ready = false;
      }
      olb_startPending = false;
      olb_resetBoard();
      olb_gameState    = OLB_STATE_TITLE;
      olb_stateStartMs = now;
      Serial.println(F("[BOOT] zurueck zum Titelbildschirm"));
      return;
    }
  }
}

/* ===========================================================================
   RENDERING
   =========================================================================== */
void olb_render(uint32_t now) {
  FastLED.clear();

  switch (olb_gameState) {

    case OLB_STATE_TITLE:
      olb_drawTitle(now);
      break;

    case OLB_STATE_PLAY:
      olb_drawSea();
      olb_drawSinkFx(now);
      olb_drawSonar(now);
      olb_drawFx(now);
      olb_drawTorpedos();
      olb_drawCannons(now);
      olb_drawAmmoCorners(now);
      break;

    case OLB_STATE_WAVECLEAR:
      olb_drawWaveClear(now);
      break;

    case OLB_STATE_GAMEOVER:
      olb_drawGameOver(now);
      break;
  }

  FastLED.show();
}

void olb_drawTitle(uint32_t now) {
  for (uint8_t row = 0; row < OLB_SEA_SIZE; row++) {
    for (uint8_t col = 0; col < OLB_SEA_SIZE; col++) {

      uint8_t src = col;
      if (row >= OLB_TITLE_WAVE_ROW0) {
        src = (col + olb_titleScroll) % OLB_SEA_SIZE;
      }

      char c = (char)pgm_read_byte(&(OLB_FRAME_TITLE[row][src]));
      CRGB color = CRGB::Black;

      switch (c) {
        case 'H': color = OLB_COL_HULL; break;
        case 'S': color = OLB_COL_SAIL; break;
        case 'M': color = OLB_COL_MAST; break;
        case 'R': color = OLB_COL_FLAG; break;
        case 'W': color = OLB_COL_WAVE; break;
        default:  continue;
      }
      olb_setPixel(col + OLB_SEA_MIN, row + OLB_SEA_MIN, color);
    }
  }

  /* Startblitz */
  if (olb_startPending) {
    bool on = ((now / 150) % 2) == 0;
    if (on) {
      for (uint8_t p = OLB_SEA_MIN; p <= OLB_SEA_MAX; p++) {
        olb_setPixel(0,  p,  OLB_COL_WHITE);
        olb_setPixel(15, p,  OLB_COL_WHITE);
        olb_setPixel(p,  0,  OLB_COL_WHITE);
        olb_setPixel(p,  15, OLB_COL_WHITE);
      }
    }
    return;
  }

  /* Bereitschaftsanzeige: eigene Bahn leuchtet in Spielerfarbe */
  for (uint8_t i = 0; i < 4; i++) {
    CRGB c = olb_cannons[i].ready ? olb_cannons[i].color
                                  : olb_scale(olb_cannons[i].color, 38);
    for (uint8_t p = OLB_SEA_MIN; p <= OLB_SEA_MAX; p++) {
      switch (olb_cannons[i].edge) {
        case OLB_EDGE_LEFT:   olb_setPixel(0,  p,  c); break;
        case OLB_EDGE_RIGHT:  olb_setPixel(15, p,  c); break;
        case OLB_EDGE_TOP:    olb_setPixel(p,  0,  c); break;
        case OLB_EDGE_BOTTOM: olb_setPixel(p,  15, c); break;
      }
    }
  }
}

void olb_drawSea() {
  for (uint8_t y = OLB_SEA_MIN; y <= OLB_SEA_MAX; y++) {
    for (uint8_t x = OLB_SEA_MIN; x <= OLB_SEA_MAX; x++) {
      CRGB c;
      switch (olb_state[y][x]) {
        case OLB_WATER: c = OLB_COL_WATER; break;
        case OLB_HIT:   c = OLB_COL_HIT;   break;
        case OLB_SUNK:  c = OLB_COL_SUNK;  break;
        default:        c = OLB_COL_FOG;   break;
      }
      olb_setPixel(x, y, c);
    }
  }
}

void olb_drawSinkFx(uint32_t now) {
  for (uint8_t i = 0; i < olb_shipCount; i++) {
    if (olb_ships[i].sinkStartMs == 0) {
      continue;
    }
    uint32_t dt = now - olb_ships[i].sinkStartMs;
    if (dt >= OLB_FX_SINK_MS) {
      continue;
    }
    /* 3 Blinkzyklen ueber die Animationsdauer */
    bool on = ((dt / (OLB_FX_SINK_MS / 6)) % 2) == 0;
    CRGB c = on ? OLB_COL_WHITE : OLB_COL_SUNK;

    for (uint8_t k = 0; k < olb_ships[i].len; k++) {
      int16_t cx = olb_ships[i].horiz ? (int16_t)olb_ships[i].x + k : (int16_t)olb_ships[i].x;
      int16_t cy = olb_ships[i].horiz ? (int16_t)olb_ships[i].y     : (int16_t)olb_ships[i].y + k;
      olb_setPixel(cx, cy, c);
    }
  }
}

void olb_drawSonar(uint32_t now) {
  if (olb_sonarX < 0) {
    return;
  }
  uint32_t dt = now - olb_sonarStartMs;
  if (dt >= OLB_SONAR_MS) {
    olb_sonarX = -1;
    olb_sonarY = -1;
    return;
  }
  bool on = ((dt / (OLB_SONAR_MS / 6)) % 2) == 0;
  if (on) {
    olb_setPixel(olb_sonarX, olb_sonarY, OLB_COL_WHITE);
  }
}

void olb_drawFx(uint32_t now) {
  for (uint8_t i = 0; i < OLB_MAX_FX; i++) {
    if (!olb_fx[i].active) {
      continue;
    }
    uint32_t dt = now - olb_fx[i].startMs;
    if (dt >= OLB_FX_HIT_MS) {
      olb_fx[i].active = false;
      continue;
    }

    if (olb_fx[i].type == OLB_FX_HIT_TYPE) {
      olb_setPixel(olb_fx[i].x, olb_fx[i].y, OLB_COL_WHITE);
      CRGB halo = olb_scale(OLB_COL_WHITE, 128);
      if (olb_inSea(olb_fx[i].x + 1, olb_fx[i].y)) olb_setPixel(olb_fx[i].x + 1, olb_fx[i].y, halo);
      if (olb_inSea(olb_fx[i].x - 1, olb_fx[i].y)) olb_setPixel(olb_fx[i].x - 1, olb_fx[i].y, halo);
      if (olb_inSea(olb_fx[i].x, olb_fx[i].y + 1)) olb_setPixel(olb_fx[i].x, olb_fx[i].y + 1, halo);
      if (olb_inSea(olb_fx[i].x, olb_fx[i].y - 1)) olb_setPixel(olb_fx[i].x, olb_fx[i].y - 1, halo);
    } else {
      olb_setPixel(olb_fx[i].x, olb_fx[i].y, OLB_COL_WRECKFX);
    }
  }
}

void olb_drawTorpedos() {
  for (uint8_t i = 0; i < OLB_MAX_TORPEDOS; i++) {
    if (!olb_torpedos[i].active) {
      continue;
    }
    CRGB c = olb_cannons[olb_torpedos[i].owner].color;

    int16_t tx = olb_torpedos[i].x - olb_torpedos[i].dx;
    int16_t ty = olb_torpedos[i].y - olb_torpedos[i].dy;
    if (olb_inSea(tx, ty)) {
      olb_setPixel(tx, ty, olb_scale(c, 102));   /* Schweif 40% */
    }
    if (olb_inSea(olb_torpedos[i].x, olb_torpedos[i].y)) {
      olb_setPixel(olb_torpedos[i].x, olb_torpedos[i].y, c);
    }
  }
}

void olb_drawCannons(uint32_t now) {
  for (uint8_t i = 0; i < 4; i++) {
    CRGB c = olb_cannons[i].color;
    if (now < olb_cannons[i].reloadUntilMs) {
      c = olb_scale(c, 51);                      /* Nachladen: 20% */
    }
    switch (olb_cannons[i].edge) {
      case OLB_EDGE_LEFT:   olb_setPixel(0,  olb_cannons[i].pos, c); break;
      case OLB_EDGE_RIGHT:  olb_setPixel(15, olb_cannons[i].pos, c); break;
      case OLB_EDGE_TOP:    olb_setPixel(olb_cannons[i].pos, 0,  c); break;
      case OLB_EDGE_BOTTOM: olb_setPixel(olb_cannons[i].pos, 15, c); break;
    }
  }
}

void olb_drawAmmoCorners(uint32_t now) {
  if (olb_ammoStart <= 0) {
    return;
  }
  uint8_t pct = (uint8_t)(((int32_t)olb_ammo * 100) / olb_ammoStart);

  CRGB c;
  if (pct > 50) {
    c = OLB_COL_AMMO_OK;
  } else if (pct > 25) {
    c = OLB_COL_AMMO_MID;
  } else if (pct > 10) {
    c = OLB_COL_AMMO_LOW;
  } else {
    c = (((now / 500) % 2) == 0) ? OLB_COL_AMMO_LOW : CRGB::Black;
  }

  olb_setPixel(0,  0,  c);
  olb_setPixel(15, 0,  c);
  olb_setPixel(0,  15, c);
  olb_setPixel(15, 15, c);
}

void olb_drawWaveClear(uint32_t now) {
  CRGB c = olb_scale(OLB_COL_GREEN, (uint8_t)(80 + (cos8((uint8_t)(now / 6)) >> 1)));

  olb_drawSymbolFrame(OLB_FRAME_CLEAR, c);

  /* Wellenzaehler in der untersten Meereszeile */
  uint8_t dots = olb_wave;
  if (dots > OLB_SEA_SIZE) {
    dots = OLB_SEA_SIZE;
  }
  for (uint8_t i = 0; i < dots; i++) {
    olb_setPixel(OLB_SEA_MIN + i, OLB_SEA_MAX, OLB_COL_SUNK);
  }
}

void olb_drawGameOver(uint32_t now) {
  /* Erst die tatsaechliche Flottenlage aufdecken */
  if (now - olb_stateStartMs < OLB_GAMEOVER_REVEAL_MS) {
    for (uint8_t y = OLB_SEA_MIN; y <= OLB_SEA_MAX; y++) {
      for (uint8_t x = OLB_SEA_MIN; x <= OLB_SEA_MAX; x++) {
        if (olb_ship[y][x] > 0 && olb_state[y][x] == OLB_FOG) {
          olb_setPixel(x, y, OLB_COL_REVEAL);
        }
      }
    }
  }

  /* Wellenzaehler in der untersten Zeile */
  uint8_t dots = olb_wave;
  if (dots > OLB_SEA_SIZE) {
    dots = OLB_SEA_SIZE;
  }
  for (uint8_t i = 0; i < dots; i++) {
    olb_setPixel(OLB_SEA_MIN - 1 + i, OLB_SEA_MAX + 1, OLB_COL_SUNK);
  }

  CRGB c = olb_scale(CRGB(255, 0, 0), (uint8_t)(60 + (cos8((uint8_t)(now / 4)) >> 1)));
  olb_drawSymbolFrame(OLB_FRAME_GAMEOVER, c);
}

void olb_drawSymbolFrame(const char frame[][OLB_SEA_SIZE + 1], CRGB color) {
  for (uint8_t row = 0; row < OLB_SEA_SIZE; row++) {
    for (uint8_t col = 0; col < OLB_SEA_SIZE; col++) {
      char ch = (char)pgm_read_byte(&(frame[row][col]));
      if (ch == 'X') {
        olb_setPixel(col + OLB_SEA_MIN, row + OLB_SEA_MIN, color);
      }
    }
  }
}

/* ===========================================================================
   STATUS / STATISTIK
   =========================================================================== */
uint8_t olb_shipsRemaining() {
  uint8_t n = 0;
  for (uint8_t i = 0; i < olb_shipCount; i++) {
    if (!olb_ships[i].sunk) {
      n++;
    }
  }
  return n;
}

bool olb_torpedosActive() {
  for (uint8_t i = 0; i < OLB_MAX_TORPEDOS; i++) {
    if (olb_torpedos[i].active) {
      return true;
    }
  }
  return false;
}

void olb_logStats() {
  uint16_t pct = 0;
  if (olb_shotsFired > 0) {
    pct = (uint16_t)(((uint32_t)olb_shotsHit * 100) / olb_shotsFired);
  }
  Serial.print(F("[OVER] Welle "));
  Serial.print(olb_wave);
  Serial.print(F(" | Punkte: "));
  Serial.print(olb_score);
  Serial.print(F(" | Treffer "));
  Serial.print(olb_shotsHit);
  Serial.print(F("/"));
  Serial.print(olb_shotsFired);
  Serial.print(F(" ("));
  Serial.print(pct);
  Serial.println(F("%)"));
}

} // namespace game_Kreuzfeuer


// ============================================================================
// LEDris - namespace game_LEDris
// ============================================================================
namespace game_LEDris {

// Arduino IDE Board: "NodeMCU 1.0 (ESP-12E Module)"
// Name: LEDris
//
// Vier Spieler teilen sich einen Tetris-Stein:
//   D5 / gelb / links   = nach links
//   D2 / grün / rechts  = nach rechts
//   D6 / blau / hoch    = drehen
//   D1 / weiß / unten   = abbremsen
//
// Taster: GPIO nach GND, INPUT_PULLUP, gedrückt = LOW.
// Matrix: WS2812B 16x16, Serpentinenlayout, Start oben rechts.
// Spielfeld: 12 Spalten breit, zentriert von x=2 bis x=13.
//
// Bilddaten sind logisch gespeichert: oben links beginnend,
// zeilenweise von links nach rechts.
//
// Benötigt: FastLED und olb_init_v1.h
// A0 bleibt unbeschaltet; keine externe Spannung an A0 anlegen.


// ----------------------------- Defines ---------------------------------


static const uint8_t MATRIX_W = 16;
static const uint8_t MATRIX_H = 16;
static const uint16_t NUM_LEDS = MATRIX_W * MATRIX_H;
static const uint8_t BRIGHTNESS = 51;  // ca. 20 %

static const uint8_t FIELD_W = 12;
static const uint8_t FIELD_X = 2;

static const uint8_t PIN_LEFT  = D5;
static const uint8_t PIN_RIGHT = D2;
static const uint8_t PIN_DOWN  = D1;
static const uint8_t PIN_UP    = D6;

static const uint16_t DEBOUNCE_MS = 30;
static const uint16_t INTRO_FRAME_MS = 45;
static const uint16_t CLEAR_FLASH_MS = 90;
static const uint8_t CLEAR_FLASH_COUNT = 4;
static const uint32_t MATRIX_SERIAL_INTERVAL_MS = 4000UL;

// ---------------------- Difficulty tuning (edit here) ------------------

static const uint16_t DIFFICULTY_START_DROP_MS = 300;  // Fallintervall zu Beginn des Spiels in Millisekunden.
static const uint16_t DIFFICULTY_MIN_DROP_MS = 75;    // Kürzestes normales Fallintervall bei hoher Schwierigkeit.
static const uint16_t DIFFICULTY_DROP_LEVEL_STEP_MS = 18; // Um so viele Millisekunden sinkt das normale Intervall pro Level.

static const uint16_t DIFFICULTY_BRAKE_STEP_MS = 55;  // So viele Millisekunden verlängert ein Druck auf Weiß das Fallintervall.

static const uint16_t DIFFICULTY_GRAVITY_TICK_MS = 120; // So oft prüft die Schwerkraft, ob sie das Intervall verkürzen soll.
static const uint16_t DIFFICULTY_GRAVITY_STEP_MS = 15;   // Um so viele Millisekunden verkürzt die Schwerkraft das Intervall pro Prüfung.

static const uint16_t DIFFICULTY_MAX_BRAKE_INTERVAL_MS = 900; // Höchstes erlaubtes Fallintervall beim Bremsen in Millisekunden.

static const uint8_t DIFFICULTY_LINES_PER_LEVEL = 4;
static const uint16_t DIFFICULTY_LINE_POINTS[5] = {
  0, 100, 300, 500, 800
};

static const uint32_t SCORE_COLOR_THRESHOLD = 1600UL;

// ------------------------------ Structs --------------------------------

struct Button {
  uint8_t pin;
  bool rawState;
  bool stableState;
  uint32_t changedAt;
  bool pressedEvent;
};

// --------------------------- Globals -----------------------------------

uint8_t board[MATRIX_H][FIELD_W];

Button buttonLeft;
Button buttonRight;
Button buttonDown;
Button buttonUp;

enum GameState : uint8_t {
  STATE_INTRO,
  STATE_PLAYING,
  STATE_CLEARING,
  STATE_GAME_OVER
};

GameState gameState = STATE_INTRO;

uint8_t currentType = 0;
uint8_t currentRotation = 0;
int8_t pieceX = 4;
int8_t pieceY = 0;

uint8_t bag[7];
uint8_t bagIndex = 7;

uint32_t score = 0;
uint16_t linesCleared = 0;
uint8_t level = 0;

uint16_t currentDropInterval = DIFFICULTY_START_DROP_MS;
uint32_t lastDropAt = 0;
uint32_t lastGravityAt = 0;

uint32_t lastIntroFrameAt = 0;
uint32_t lastClearFlashAt = 0;
uint32_t gameOverStartedAt = 0;
uint32_t lastMatrixSerialAt = 0;

uint16_t introFrame = 0;
uint8_t clearFlashCount = 0;
bool clearVisible = true;
bool fullRows[MATRIX_H];

// ------------------------- Function prototypes -------------------------

void initButton(Button &button, uint8_t pin);
void updateButton(Button &button, uint32_t now);
void clearButtonEvents();

void clearLeds();
void setPixel(int8_t x, int8_t y, const CRGB &color);
void showFrame();

void startIntro();
void updateIntro(uint32_t now);
void drawIntro();
void drawIntroLetter(uint8_t letter, int8_t x, int8_t y,
                     const CRGB &color);
void drawIntroTitle();

void startGame();
void resetBoard();
void refillBag();
uint8_t nextPiece();
void spawnPiece();

uint16_t pieceRowMask(uint8_t type, uint8_t rotation, uint8_t row);
bool pieceFits(uint8_t type, uint8_t rotation, int8_t x, int8_t y);
bool movePiece(int8_t dx, int8_t dy);
void rotatePiece();
void brakePiece();
void lockPiece();
void findFullRows();
void finishClear();
void gameOver();

uint16_t baseDropInterval();
uint16_t maxDropInterval();

CRGB pieceColor(uint8_t type);
void drawPiece(uint8_t type, int8_t x, int8_t y, uint8_t rotation,
               const CRGB &color);
void drawScoreBar();
void drawSidePanels();
void drawGame();
void drawDigit(uint8_t digit, int8_t x, int8_t y, const CRGB &color);
void drawScoreDigits(uint32_t value, int8_t x, int8_t y,
                     uint8_t digitCount, const CRGB &color);
void drawGameOver(uint32_t now);

void printMatrixToSerial(uint32_t now);

// ------------------------------- Setup ---------------------------------

void setupGame() {
  Serial.begin(115200);
  Serial.println();
  Serial.println(F("oLb Team Tetris startet"));

  pinMode(PIN_LEFT, INPUT_PULLUP);
  pinMode(PIN_RIGHT, INPUT_PULLUP);
  pinMode(PIN_DOWN, INPUT_PULLUP);
  pinMode(PIN_UP, INPUT_PULLUP);

  initButton(buttonLeft, PIN_LEFT);
  initButton(buttonRight, PIN_RIGHT);
  initButton(buttonDown, PIN_DOWN);
  initButton(buttonUp, PIN_UP);

  score = 0;
  linesCleared = 0;
  level = 0;

  FastLED.setBrightness(BRIGHTNESS);


  FastLED.clear();
  FastLED.show();
  if (!olb_waitMs(1000)) return;

  startIntro();
}

// -------------------------------- Loop ---------------------------------

void loopGame() {
  if (olb_checkReturn()) return;
  const uint32_t now = millis();

  updateButton(buttonLeft, now);
  updateButton(buttonRight, now);
  updateButton(buttonDown, now);
  updateButton(buttonUp, now);

  switch (gameState) {
    case STATE_INTRO:
      updateIntro(now);
      break;

    case STATE_PLAYING:
      if (buttonLeft.pressedEvent) {
        movePiece(-1, 0);
      }

      if (buttonRight.pressedEvent) {
        movePiece(1, 0);
      }

      if (buttonUp.pressedEvent) {
        rotatePiece();
      }

      if (buttonDown.pressedEvent) {
        brakePiece();
      }

      // Die Schwerkraft zieht das Intervall allmählich zurück
      // zum normalen Wert. Sie verändert nicht den Fall-Timer.
      if ((uint32_t)(now - lastGravityAt) >=
          DIFFICULTY_GRAVITY_TICK_MS) {
        lastGravityAt = now;

        const uint16_t normalInterval = baseDropInterval();

        if (currentDropInterval > normalInterval) {
          const uint16_t difference =
              currentDropInterval - normalInterval;

          if (difference <= DIFFICULTY_GRAVITY_STEP_MS) {
            currentDropInterval = normalInterval;
          } else {
            currentDropInterval -= DIFFICULTY_GRAVITY_STEP_MS;
          }
        }
      }

      // Ein Schritt nach unten pro Fallintervall.
      // lastDropAt wird nur nach einem erfolgreichen Schritt gesetzt.
      // Die Bremse setzt diesen Timer ausdrücklich NICHT zurück.
      if (gameState == STATE_PLAYING &&
          (uint32_t)(now - lastDropAt) >= currentDropInterval) {
        if (movePiece(0, 1)) {
          lastDropAt = now;
        } else {
          lockPiece();
        }
      }

      if (gameState == STATE_PLAYING) {
        drawGame();
      }
      break;

    case STATE_CLEARING:
      if ((uint32_t)(now - lastClearFlashAt) >= CLEAR_FLASH_MS) {
        lastClearFlashAt = now;
        clearVisible = !clearVisible;
        ++clearFlashCount;

        if (clearFlashCount >= CLEAR_FLASH_COUNT * 2) {
          finishClear();
        } else {
          drawGame();
        }
      }
      break;

    case STATE_GAME_OVER:
      if (buttonLeft.pressedEvent || buttonRight.pressedEvent ||
          buttonDown.pressedEvent || buttonUp.pressedEvent) {
        startGame();
      } else {
        drawGameOver(now);
      }
      break;
  }

  // printMatrixToSerial(now);
  clearButtonEvents();
}

// ------------------------- Serial Matrix Output ------------------------

void printMatrixToSerial(uint32_t now) {
  if ((uint32_t)(now - lastMatrixSerialAt) <
      MATRIX_SERIAL_INTERVAL_MS) {
    return;
  }

  lastMatrixSerialAt = now;

  static const char hexDigits[] = "0123456789ABCDEF";

  for (uint8_t y = 0; y < MATRIX_H; ++y) {
    for (uint8_t x = 0; x < MATRIX_W; ++x) {
      const CRGB &pixel = leds[olb_xy(x, y)];
      const uint8_t channels[3] = { pixel.r, pixel.g, pixel.b };

      for (uint8_t channel = 0; channel < 3; ++channel) {
        Serial.write(hexDigits[channels[channel] >> 4]);
        Serial.write(hexDigits[channels[channel] & 0x0F]);
      }

      if (x < MATRIX_W - 1) {
        Serial.write(' ');
      }
    }

    Serial.println();
  }
}

// --------------------------- Button Logic ------------------------------

void initButton(Button &button, uint8_t pin) {
  button.pin = pin;
  button.rawState = digitalRead(pin);
  button.stableState = button.rawState;
  button.changedAt = millis();
  button.pressedEvent = false;
}

void updateButton(Button &button, uint32_t now) {
  const bool reading = digitalRead(button.pin);

  if (reading != button.rawState) {
    button.rawState = reading;
    button.changedAt = now;
  }

  if (reading != button.stableState &&
      (uint32_t)(now - button.changedAt) >= DEBOUNCE_MS) {
    button.stableState = reading;

    if (button.stableState == LOW) {
      button.pressedEvent = true;
    }
  }
}

void clearButtonEvents() {
  buttonLeft.pressedEvent = false;
  buttonRight.pressedEvent = false;
  buttonDown.pressedEvent = false;
  buttonUp.pressedEvent = false;
}

// ------------------------- Matrix Rendering ----------------------------

void clearLeds() {
  fill_solid(leds, NUM_LEDS, CRGB::Black);
}

void setPixel(int8_t x, int8_t y, const CRGB &color) {
  if (x < 0 || x >= MATRIX_W || y < 0 || y >= MATRIX_H) {
    return;
  }

  leds[olb_xy((uint8_t)x, (uint8_t)y)] = color;
}

void showFrame() {
  FastLED.show();
}

// -------------------------------- Intro --------------------------------

void startIntro() {
  gameState = STATE_INTRO;
  introFrame = 0;
  lastIntroFrameAt = millis();
  drawIntro();
}

void updateIntro(uint32_t now) {
  if (buttonLeft.pressedEvent || buttonRight.pressedEvent ||
      buttonDown.pressedEvent || buttonUp.pressedEvent) {
    startGame();
    return;
  }

  if ((uint32_t)(now - lastIntroFrameAt) >= INTRO_FRAME_MS) {
    lastIntroFrameAt = now;
    ++introFrame;
    drawIntro();
  }
}

void drawIntro() {
  clearLeds();

  for (uint8_t y = 0; y < MATRIX_H; ++y) {
    for (uint8_t x = 0; x < MATRIX_W; ++x) {
      const uint8_t d =
          (uint8_t)(x + y + (uint8_t)(introFrame * 3U));
      const uint8_t hue = d * 7;
      const bool edge = (x == 0 || x == MATRIX_W - 1 ||
                         y == 0 || y == MATRIX_H - 1);

      if (edge || ((x + y + introFrame) % 5 == 0)) {
        setPixel(x, y, CHSV(hue, 255, edge ? 180 : 100));
      }
    }
  }

  for (uint8_t y = 2; y < 9; ++y) {
    for (uint8_t x = 0; x < MATRIX_W; ++x) {
      setPixel(x, y, CRGB(0, 0, 12));
    }
  }

  drawIntroTitle();
  showFrame();
}

void drawIntroLetter(uint8_t letter, int8_t x, int8_t y,
                     const CRGB &color) {
  static const uint8_t glyphs[6][5] = {
    { 0b100, 0b100, 0b100, 0b100, 0b111 }, // L
    { 0b111, 0b100, 0b110, 0b100, 0b111 }, // E
    { 0b110, 0b101, 0b101, 0b101, 0b110 }, // D
    { 0b110, 0b101, 0b110, 0b101, 0b101 }, // R
    { 0b111, 0b010, 0b010, 0b010, 0b111 }, // I
    { 0b111, 0b100, 0b111, 0b001, 0b111 }  // S
  };

  if (letter >= 6) {
    return;
  }

  for (uint8_t row = 0; row < 5; ++row) {
    for (uint8_t col = 0; col < 3; ++col) {
      if (glyphs[letter][row] & (1U << (2U - col))) {
        setPixel(x + col, y + row, color);
      }
    }
  }
}

void drawIntroTitle() {
  static const uint8_t title[6] = { 0, 1, 2, 3, 4, 5 };
  const int8_t titleWidth = 23;
  const uint16_t travel = MATRIX_W + titleWidth + 1U;

  const int8_t origin = (int8_t)MATRIX_W -
      (int8_t)((introFrame / 3U) % travel);

  for (uint8_t i = 0; i < 6; ++i) {
    const uint8_t hue = (uint8_t)(introFrame * 5U + i * 28U);

    drawIntroLetter(title[i], origin + (int8_t)(i * 4U), 3,
                    CHSV(hue, 255, 255));
  }
}

// ----------------------------- Game Setup ------------------------------

void startGame() {
  const uint32_t gameSeed = ESP.random() ^ micros() ^ millis();
  randomSeed(gameSeed);

  resetBoard();
  score = 0;
  linesCleared = 0;
  level = 0;
  bagIndex = 7;
  refillBag();

  currentDropInterval = DIFFICULTY_START_DROP_MS;
  gameState = STATE_PLAYING;
  spawnPiece();

  lastDropAt = millis();
  lastGravityAt = lastDropAt;

  if (gameState == STATE_PLAYING) {
    drawGame();
  }
}

void resetBoard() {
  memset(board, 0, sizeof(board));
  memset(fullRows, 0, sizeof(fullRows));
}

void refillBag() {
  for (uint8_t i = 0; i < 7; ++i) {
    bag[i] = i;
  }

  for (int8_t i = 6; i > 0; --i) {
    const uint8_t j = (uint8_t)random(i + 1);
    const uint8_t temp = bag[i];
    bag[i] = bag[j];
    bag[j] = temp;
  }

  bagIndex = 0;
}

uint8_t nextPiece() {
  if (bagIndex >= 7) {
    refillBag();
  }

  return bag[bagIndex++];
}

void spawnPiece() {
  currentType = nextPiece();
  currentRotation = 0;
  pieceX = 4;
  pieceY = 0;

  if (!pieceFits(currentType, currentRotation, pieceX, pieceY)) {
    gameOver();
    return;
  }

  currentDropInterval = baseDropInterval();

  // Jedes neue Teil startet mit einem frischen Fallintervall.
  lastDropAt = millis();
  lastGravityAt = lastDropAt;
  gameState = STATE_PLAYING;
}

// ---------------------------- Piece Shapes -----------------------------

uint16_t pieceRowMask(uint8_t type, uint8_t rotation, uint8_t row) {
  static const uint8_t base[7][4] = {
    { 0b0000, 0b1111, 0b0000, 0b0000 }, // I
    { 0b0110, 0b0110, 0b0000, 0b0000 }, // O
    { 0b0010, 0b0111, 0b0000, 0b0000 }, // T
    { 0b0110, 0b1100, 0b0000, 0b0000 }, // S
    { 0b1100, 0b0110, 0b0000, 0b0000 }, // Z
    { 0b1000, 0b1110, 0b0000, 0b0000 }, // J
    { 0b0010, 0b1110, 0b0000, 0b0000 }  // L
  };

  uint16_t result = 0;

  for (uint8_t y = 0; y < 4; ++y) {
    for (uint8_t x = 0; x < 4; ++x) {
      if ((base[type][y] & (1U << (3U - x))) == 0) {
        continue;
      }

      uint8_t rx = x;
      uint8_t ry = y;

      if (type != 1) {
        for (uint8_t r = 0; r < (rotation & 3U); ++r) {
          const uint8_t oldX = rx;
          rx = (uint8_t)(3U - ry);
          ry = oldX;
        }
      }

      if (ry == row) {
        result |= (uint16_t)1U << rx;
      }
    }
  }

  return result;
}

// ----------------------------- Gameplay --------------------------------

bool pieceFits(uint8_t type, uint8_t rotation, int8_t x, int8_t y) {
  for (uint8_t py = 0; py < 4; ++py) {
    const uint16_t mask = pieceRowMask(type, rotation, py);

    for (uint8_t px = 0; px < 4; ++px) {
      if ((mask & ((uint16_t)1U << px)) == 0) {
        continue;
      }

      const int8_t sx = x + (int8_t)px;
      const int8_t sy = y + (int8_t)py;

      if (sx < 0 || sx >= FIELD_W || sy >= MATRIX_H) {
        return false;
      }

      if (sy >= 0 && board[(uint8_t)sy][(uint8_t)sx] != 0) {
        return false;
      }
    }
  }

  return true;
}

bool movePiece(int8_t dx, int8_t dy) {
  const int8_t newX = pieceX + dx;
  const int8_t newY = pieceY + dy;

  if (!pieceFits(currentType, currentRotation, newX, newY)) {
    return false;
  }

  pieceX = newX;
  pieceY = newY;
  return true;
}

void rotatePiece() {
  if (currentType == 1) {
    return;
  }

  const uint8_t newRotation = (currentRotation + 1U) & 3U;

  if (pieceFits(currentType, newRotation, pieceX, pieceY)) {
    currentRotation = newRotation;
  } else if (pieceFits(currentType, newRotation, pieceX - 1, pieceY)) {
    --pieceX;
    currentRotation = newRotation;
  } else if (pieceFits(currentType, newRotation, pieceX + 1, pieceY)) {
    ++pieceX;
    currentRotation = newRotation;
  }
}

// Weiß verlängert nur das Fallintervall. Es setzt lastDropAt NICHT zurück.
// Dadurch kann schnelles Drücken bremsen, aber den Stein nicht anhalten.
void brakePiece() {
  const uint16_t normalInterval = baseDropInterval();
  const uint16_t ceiling = maxDropInterval();

  if (currentDropInterval < normalInterval) {
    currentDropInterval = normalInterval;
  }

  if (currentDropInterval < ceiling) {
    uint32_t slowed =
        (uint32_t)currentDropInterval + DIFFICULTY_BRAKE_STEP_MS;

    if (slowed > ceiling) {
      slowed = ceiling;
    }

    currentDropInterval = (uint16_t)slowed;
  }
}

void lockPiece() {
  bool aboveBoard = false;

  for (uint8_t py = 0; py < 4; ++py) {
    const uint16_t mask = pieceRowMask(currentType, currentRotation, py);

    for (uint8_t px = 0; px < 4; ++px) {
      if ((mask & ((uint16_t)1U << px)) == 0) {
        continue;
      }

      const int8_t sx = pieceX + (int8_t)px;
      const int8_t sy = pieceY + (int8_t)py;

      if (sy < 0) {
        aboveBoard = true;
      } else if (sx >= 0 && sx < FIELD_W && sy < MATRIX_H) {
        board[(uint8_t)sy][(uint8_t)sx] = currentType + 1;
      }
    }
  }

  if (aboveBoard) {
    gameOver();
    return;
  }

  findFullRows();

  bool found = false;

  for (uint8_t y = 0; y < MATRIX_H; ++y) {
    if (fullRows[y]) {
      found = true;
      break;
    }
  }

  if (found) {
    gameState = STATE_CLEARING;
    clearVisible = true;
    clearFlashCount = 0;
    lastClearFlashAt = millis();
    drawGame();
  } else {
    spawnPiece();
  }
}

void findFullRows() {
  memset(fullRows, 0, sizeof(fullRows));

  for (uint8_t y = 0; y < MATRIX_H; ++y) {
    bool full = true;

    for (uint8_t x = 0; x < FIELD_W; ++x) {
      if (board[y][x] == 0) {
        full = false;
        break;
      }
    }

    fullRows[y] = full;
  }
}

void finishClear() {
  uint8_t removedRows = 0;

  for (uint8_t y = 0; y < MATRIX_H; ++y) {
    if (fullRows[y]) {
      ++removedRows;
    }
  }

  int8_t writeY = MATRIX_H - 1;

  for (int8_t readY = MATRIX_H - 1; readY >= 0; --readY) {
    if (!fullRows[(uint8_t)readY]) {
      if (writeY != readY) {
        memcpy(board[(uint8_t)writeY], board[(uint8_t)readY], FIELD_W);
      }

      --writeY;
    }
  }

  while (writeY >= 0) {
    memset(board[(uint8_t)writeY], 0, FIELD_W);
    --writeY;
  }

  if (removedRows > 0) {
    const uint8_t index = removedRows > 4 ? 4 : removedRows;

    score += (uint32_t)DIFFICULTY_LINE_POINTS[index] * (level + 1U);
    linesCleared += removedRows;
    level = linesCleared / DIFFICULTY_LINES_PER_LEVEL;
  }

  memset(fullRows, 0, sizeof(fullRows));
  spawnPiece();
}

void gameOver() {
  gameState = STATE_GAME_OVER;
  gameOverStartedAt = millis();

  Serial.print(F("Game Over. Score: "));
  Serial.print(score);
  Serial.print(F(" | Reihen: "));
  Serial.println(linesCleared);
}

// --------------------------- Speed / Scoring ---------------------------

uint16_t baseDropInterval() {
  uint32_t interval = DIFFICULTY_START_DROP_MS;
  const uint32_t reduction =
      (uint32_t)level * DIFFICULTY_DROP_LEVEL_STEP_MS;

  if (reduction >=
      DIFFICULTY_START_DROP_MS - DIFFICULTY_MIN_DROP_MS) {
    interval = DIFFICULTY_MIN_DROP_MS;
  } else {
    interval -= reduction;
  }

  return (uint16_t)interval;
}

uint16_t maxDropInterval() {
  uint32_t result = (uint32_t)baseDropInterval() * 2U;

  if (result > DIFFICULTY_MAX_BRAKE_INTERVAL_MS) {
    result = DIFFICULTY_MAX_BRAKE_INTERVAL_MS;
  }

  return (uint16_t)result;
}

// ------------------------------ Drawing --------------------------------

CRGB pieceColor(uint8_t type) {
  switch (type) {
    case 0: return CRGB(30, 210, 255);
    case 1: return CRGB(255, 220, 20);
    case 2: return CRGB(190, 45, 255);
    case 3: return CRGB(50, 255, 90);
    case 4: return CRGB(255, 45, 65);
    case 5: return CRGB(50, 90, 255);
    default: return CRGB(255, 120, 20);
  }
}

void drawPiece(uint8_t type, int8_t x, int8_t y, uint8_t rotation,
               const CRGB &color) {
  for (uint8_t py = 0; py < 4; ++py) {
    const uint16_t mask = pieceRowMask(type, rotation, py);

    for (uint8_t px = 0; px < 4; ++px) {
      if (mask & ((uint16_t)1U << px)) {
        setPixel(FIELD_X + x + (int8_t)px, y + (int8_t)py, color);
      }
    }
  }
}

void drawScoreBar() {
  uint32_t unit;
  CRGB barColor;

  if (score > 10000UL) {
    unit = 10000UL;
    barColor = CRGB(255, 40, 180);
  } else if (score > 1000UL) {
    unit = 1000UL;
    barColor = CRGB(40, 100, 255);
  } else {
    unit = 100UL;
    barColor = CRGB(40, 255, 70);
  }

  uint32_t scorePixels = score / unit;

  if (scorePixels > MATRIX_H) {
    scorePixels = MATRIX_H;
  }

  for (uint8_t i = 0; i < scorePixels; ++i) {
    setPixel(0, MATRIX_H - 1 - i, barColor);
  }
}

void drawSidePanels() {
  drawScoreBar();

  uint8_t levelPixels = level + 1U;

  if (levelPixels > MATRIX_H) {
    levelPixels = MATRIX_H;
  }

  for (uint8_t i = 0; i < levelPixels; ++i) {
    setPixel(15, MATRIX_H - 1 - i, CHSV(160 + i * 7, 255, 220));
  }

  for (uint8_t y = 0; y < MATRIX_H; ++y) {
    setPixel(1, y, CRGB(20, 25, 45));
    setPixel(14, y, CRGB(20, 25, 45));
  }
}

void drawGame() {
  clearLeds();

  for (uint8_t y = 0; y < MATRIX_H; ++y) {
    for (uint8_t x = 0; x < FIELD_W; ++x) {
      if (board[y][x] != 0) {
        setPixel(FIELD_X + x, y, pieceColor(board[y][x] - 1));
      }
    }
  }

  if (gameState == STATE_CLEARING && clearVisible) {
    for (uint8_t y = 0; y < MATRIX_H; ++y) {
      if (!fullRows[y]) {
        continue;
      }

      for (uint8_t x = 0; x < FIELD_W; ++x) {
        setPixel(FIELD_X + x, y, CRGB::White);
      }
    }
  }

  if (gameState == STATE_PLAYING || gameState == STATE_CLEARING) {
    drawPiece(currentType, pieceX, pieceY, currentRotation,
              pieceColor(currentType));
  }

  drawSidePanels();
  showFrame();
}

void drawDigit(uint8_t digit, int8_t x, int8_t y, const CRGB &color) {
  static const uint8_t glyphs[10][5] = {
    { 0b111, 0b101, 0b101, 0b101, 0b111 },
    { 0b010, 0b110, 0b010, 0b010, 0b111 },
    { 0b111, 0b001, 0b111, 0b100, 0b111 },
    { 0b111, 0b001, 0b111, 0b001, 0b111 },
    { 0b101, 0b101, 0b111, 0b001, 0b001 },
    { 0b111, 0b100, 0b111, 0b001, 0b111 },
    { 0b111, 0b100, 0b111, 0b101, 0b111 },
    { 0b111, 0b001, 0b010, 0b010, 0b010 },
    { 0b111, 0b101, 0b111, 0b101, 0b111 },
    { 0b111, 0b101, 0b111, 0b001, 0b111 }
  };

  if (digit > 9) {
    return;
  }

  for (uint8_t row = 0; row < 5; ++row) {
    for (uint8_t col = 0; col < 3; ++col) {
      if (glyphs[digit][row] & (1U << (2U - col))) {
        setPixel(x + col, y + row, color);
      }
    }
  }
}

void drawScoreDigits(uint32_t value, int8_t x, int8_t y,
                     uint8_t digitCount, const CRGB &color) {
  uint32_t divisor = 1;

  for (uint8_t i = 1; i < digitCount; ++i) {
    divisor *= 10U;
  }

  for (uint8_t i = 0; i < digitCount; ++i) {
    const uint8_t digit = (uint8_t)((value / divisor) % 10U);

    drawDigit(digit, x + (int8_t)(i * 4U), y, color);

    if (divisor > 1) {
      divisor /= 10U;
    }
  }
}

void drawGameOver(uint32_t now) {
  clearLeds();

  const uint8_t phase = (uint8_t)((now - gameOverStartedAt) / 20U);

  for (uint8_t y = 0; y < MATRIX_H; ++y) {
    for (uint8_t x = 0; x < MATRIX_W; ++x) {
      const uint8_t hue = (uint8_t)(phase + x * 9U + y * 7U);
      const uint8_t value =
          ((x + y + phase / 4U) & 1U) ? 70 : 25;

      setPixel(x, y, CHSV(hue, 220, value));
    }
  }

  const CRGB scoreColor = (score > SCORE_COLOR_THRESHOLD)
      ? CRGB(255, 70, 25)
      : CHSV(phase + 80, 180, 255);

  if (score <= 9999UL) {
    drawScoreDigits(score, 0, 5, 4, scoreColor);
  } else {
    uint8_t digitCount = 1;
    uint32_t remaining = score;

    while (remaining >= 10U) {
      remaining /= 10U;
      ++digitCount;
    }

    uint32_t divisor = 1;

    for (uint8_t i = 1; i < digitCount; ++i) {
      divisor *= 10U;
    }

    const int16_t textWidth = (int16_t)digitCount * 4 - 1;
    const uint16_t travel = MATRIX_W + textWidth;
    const uint32_t scrollStep =
        (now - gameOverStartedAt) / 100U;

    const int16_t origin = (int16_t)MATRIX_W -
        (int16_t)(scrollStep % travel);

    uint32_t value = score;

    for (uint8_t i = 0; i < digitCount; ++i) {
      const uint8_t digit = (uint8_t)(value / divisor);

      drawDigit(digit, (int8_t)(origin + (int16_t)i * 4),
                5, scoreColor);

      value %= divisor;

      if (divisor > 1) {
        divisor /= 10U;
      }
    }
  }

  for (uint8_t x = 0; x < MATRIX_W; ++x) {
    setPixel(x, 0, CHSV(phase + x * 12U, 255, 180));
    setPixel(x, 15, CHSV(phase + x * 12U + 80, 255, 180));
  }

  showFrame();
}

} // namespace game_LEDris

// Cleanup remaining macros of this game section


// ============================================================================
// Lux - namespace game_Lux
// ============================================================================
namespace game_Lux {

// Name: LUX


static const auto NUM_LEDS = 256;
static const auto BRIGHTNESS = 50;


// Pinbelegung der Buttons
static const auto BUTTON_1 = D5;
static const auto BUTTON_2 = D2;
static const auto BUTTON_3 = D6;
static const auto BUTTON_4 = D1;
static const auto BUTTON_5 = D7;

// Farben für die Buttons
CRGB buttonColors[] = {
    CRGB::Yellow,    
    CRGB::Green,  
    CRGB::Blue,   
    CRGB::White,  
};

// LED-Matrix Array (16x16)
int ledMatrix[16][16];
int matrixRotation = 0; // Rotation des Levels und des Timers 0, 1, 2 oder 3 (je 90°)

// Geschwindigkeit in LEDs pro Sekunde
const float SPEED_INCREMENT = 0.5;
float speedX = 0.0;
float speedY = 0.0;

// Position des Punkts
float posX = 7.0;
float posY = 8.0;

// Position des grünen Punkts
int targetX = -1;
int targetY = -1;

// Punkte zählen
int score = 0;

// Leben zählen
int lives = 3;

// für Timer pro Level
unsigned long startTime;
int timerSpeed = 3000;

const int digit_0[5] = {
    0b11110000,
    0b10010000,
    0b10010000,
    0b10010000,
    0b11110000
};

const int digit_1[5] = {
    0b00100000,
    0b01100000,
    0b00100000,
    0b00100000,
    0b00100000
};

const int digit_2[5] = {
    0b11110000,
    0b00010000,
    0b11110000,
    0b10000000,
    0b11110000
};

const int digit_3[5] = {
    0b11110000,
    0b00010000,
    0b11110000,
    0b00010000,
    0b11110000
};

const int digit_4[5] = {
    0b10010000,
    0b10010000,
    0b11110000,
    0b00010000,
    0b00010000
};

const int digit_5[5] = {
    0b11110000,
    0b10000000,
    0b11110000,
    0b00010000,
    0b11110000
};

const int digit_6[5] = {
    0b11110000,
    0b10000000,
    0b11110000,
    0b10010000,
    0b11110000
};

const int digit_7[5] = {
    0b11110000,
    0b00010000,
    0b00010000,
    0b00010000,
    0b00010000
};

const int digit_8[5] = {
    0b11110000,
    0b10010000,
    0b11110000,
    0b10010000,
    0b11110000
};

const int digit_9[5] = {
    0b11110000,
    0b10010000,
    0b11110000,
    0b00010000,
    0b11110000
};

// =============================================================================
// BITMAP-RASTER IM FLASH (PROGMEM)
// Farbcodes: 0:Schwarz, 1:Grün, 2:Gelb, 3:Rot, 6:Weiß, 7:Blau
// =============================================================================

// Screens
const uint8_t PROGMEM SCREEN_SETUP[16][16] = {
    {3,3,0,0,0,0,0,0,0,3,3,0,3,0,3,0},
    {3,0,3,0,0,0,0,0,3,0,0,0,3,0,3,0},
    {3,3,0,0,3,0,3,0,0,3,0,0,3,3,3,0},
    {3,0,0,0,3,0,3,0,0,0,3,0,3,0,3,0},
    {3,0,0,0,3,3,3,0,3,3,0,0,3,0,3,0},
    {7,7,0,0,0,0,0,7,7,7,0,0,7,7,0,0},
    {7,0,7,0,0,0,0,0,7,0,0,7,0,0,0,2},
    {7,7,0,0,7,0,7,0,7,0,0,0,7,0,0,0},
    {7,0,7,0,7,0,7,0,7,0,0,0,0,7,0,2},
    {7,7,0,0,7,7,7,0,7,0,0,7,7,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,1,0,1,1,1,0,1,0,0,1,1,0,1,1,1},
    {1,0,0,0,1,0,0,1,0,0,1,0,1,0,1,0},
    {0,1,0,0,1,0,1,0,1,0,1,1,0,0,1,0},
    {0,0,1,0,1,0,1,1,1,0,1,0,1,0,1,0},
    {1,1,0,0,1,0,1,0,1,0,1,0,1,0,1,0}
};

const uint8_t PROGMEM SCREEN_GAMEOVER[16][16] = {
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,1,0,0,0,1,0,0,1,0,1,0,1,1,1,0},
    {1,0,0,0,1,0,1,0,1,1,1,0,1,0,0,0},
    {1,0,0,0,1,0,1,0,1,0,1,0,1,1,0,0},
    {1,0,1,0,1,1,1,0,1,0,1,0,1,0,0,0},
    {0,1,0,0,1,0,1,0,1,0,1,0,1,1,1,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,3,0,0,3,0,3,0,3,3,3,0,3,3,0},
    {0,3,0,3,0,3,0,3,0,3,0,0,0,3,0,3},
    {0,3,0,3,0,3,0,3,0,3,3,0,0,3,3,0},
    {0,3,0,3,0,0,3,0,0,3,0,0,0,3,0,3},
    {0,0,3,0,0,0,3,0,0,3,3,3,0,3,0,3},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}
};

const uint8_t PROGMEM SCREEN_LEVEL[16][16] = {
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1},
    {1,0,0,0,1,0,0,1,0,1,0,0,1,0,0,1},
    {1,0,0,1,1,1,0,1,0,1,0,1,1,1,0,1},
    {1,0,0,1,0,0,0,1,0,1,0,1,0,0,0,1},
    {1,1,0,0,1,1,0,0,1,0,0,0,1,1,0,1},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}
};

const uint8_t PROGMEM SCREEN_LIVES[16][16] = {
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,2,0,0,2,0,0,0,0,0,0,0,0,0,0,0},
    {0,2,0,0,0,0,2,0,2,0,0,2,0,0,0,2},
    {0,2,0,0,2,0,2,0,2,0,2,2,2,0,2,0},
    {0,2,0,0,2,0,2,0,2,0,2,0,0,0,0,2},
    {0,2,2,0,2,0,0,2,0,0,0,2,2,0,2,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}
};

const uint8_t PROGMEM SCREEN_PKT[16][16] = {
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
    {0,0,6,6,0,0,6,0,6,0,6,6,6,0,0,0},
    {0,0,6,0,6,0,6,0,6,0,0,6,0,0,0,0},
    {0,0,6,6,0,0,6,6,0,0,0,6,0,0,0,0},
    {0,0,6,0,0,0,6,0,6,0,0,6,0,0,0,0},
    {0,0,6,0,0,0,6,0,6,0,0,6,0,0,6,0},
    {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}
};


// Level 01 bis 10
const uint8_t PROGMEM LEVELS[13][16][16] = {
    {
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,3,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,3,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,3,0,0,0,0},
        {0,0,1,0,0,0,0,0,0,0,0,3,0,2,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,3,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,3,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,3,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}
    },
    // Level 02: Zwei vertikale Balken
    {
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,3,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,3,0,0,0,0,0,0,0,0,3,0,0,0},
        {0,2,0,3,0,0,0,0,0,0,0,0,3,0,0,0},
        {0,0,0,3,0,0,0,0,0,0,0,0,3,0,0,0},
        {0,0,0,3,0,0,0,0,0,0,0,0,3,0,0,0},
        {0,0,0,3,0,0,0,0,0,0,0,0,3,0,1,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,3,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,3,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,3,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}
    },

    {
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,3,3,0,0,3,3,0,0,0,0,0},
        {0,0,0,0,0,3,0,0,0,0,3,0,0,0,0,0},
        {0,0,0,0,0,3,0,2,0,0,3,0,0,0,0,0},
        {0,0,0,0,0,3,0,0,0,0,3,0,0,0,0,0},
        {0,0,0,0,0,3,3,3,3,3,3,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,1,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}
    },
    // Level 04:
    {
        {3,0,0,0,3,0,0,2,0,0,3,0,0,0,3,0},
        {3,0,0,0,3,0,0,0,0,0,3,0,0,0,3,0},
        {0,3,0,3,0,0,0,0,0,0,0,3,0,3,0,0},
        {0,3,0,3,0,0,0,0,0,0,0,3,0,3,0,0},
        {0,0,3,0,0,0,0,0,0,0,0,0,3,0,0,0},
        {0,0,3,0,0,0,0,0,0,0,0,0,3,0,0,0},
        {0,0,0,0,0,3,0,0,0,3,0,0,0,0,0,0},
        {0,0,0,0,0,3,0,0,0,3,0,0,0,0,0,0},
        {0,0,0,0,0,0,3,0,3,0,0,0,0,0,0,0},
        {0,0,3,0,0,0,3,0,3,0,0,0,3,0,0,0},
        {0,0,3,0,0,0,0,3,0,0,0,0,3,0,0,0},
        {0,3,0,3,0,0,0,3,0,0,0,3,0,3,0,0},
        {0,3,0,3,0,0,0,0,0,0,0,3,0,3,0,0},
        {3,0,0,0,3,0,0,0,0,0,3,0,0,0,3,0},
        {3,0,0,0,3,0,0,0,0,0,3,0,0,0,3,0},
        {0,0,0,0,0,0,0,1,0,0,0,0,0,0,0,0}
    },
    // Level 05:
    {
        {0,0,0,0,0,0,0,0,2,0,3,3,3,3,3,3},
        {0,0,3,3,0,3,3,0,0,0,3,3,3,3,3,3},
        {0,3,3,3,3,3,3,3,0,0,0,3,3,3,3,3},
        {0,3,3,3,3,3,3,3,0,0,0,0,3,3,3,0},
        {0,0,3,3,3,3,3,0,0,0,0,0,0,3,0,0},
        {0,0,0,3,3,3,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,3,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,3,3,0,3,3},
        {0,3,3,0,3,3,0,0,0,0,3,3,3,3,3,3},
        {3,3,3,3,3,3,3,0,0,0,3,3,3,3,3,3},
        {3,3,3,3,3,3,3,0,0,0,0,3,3,3,3,3},
        {0,3,3,3,3,3,0,0,0,0,0,0,3,3,3,0},
        {0,0,3,3,3,0,0,0,0,0,0,0,0,3,0,0},
        {0,1,0,3,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}
    },
    // Level 06:
    {
        {3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3},
        {0,3,0,0,0,0,0,0,2,0,0,0,0,0,3,0},
        {0,0,3,0,0,0,0,0,0,0,0,0,0,3,0,0},
        {0,0,0,3,0,0,0,3,3,0,0,0,3,0,0,0},
        {0,0,0,0,3,0,0,0,0,0,0,3,0,0,0,0},
        {0,0,0,0,0,3,0,0,0,0,3,0,0,0,0,0},
        {0,0,0,0,0,0,3,0,0,3,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,3,0,0,3,0,0,0,0,0,0},
        {0,0,0,0,0,3,0,0,0,0,3,0,0,0,0,0},
        {0,0,0,0,3,0,0,0,0,0,0,3,0,0,0,0},
        {0,0,0,3,0,0,0,3,3,0,0,0,3,0,0,0},
        {0,0,3,0,0,0,0,0,0,0,0,0,0,3,0,0},
        {0,3,0,0,0,0,0,1,0,0,0,0,0,0,3,0},
        {3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}
    },
    // Level 07:
    {
        {0,0,0,0,0,0,0,2,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {3,0,3,0,3,0,3,0,3,0,3,0,3,0,3,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,3,0,3,0,3,0,3,0,3,0,3,0,3,0,3},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,1,0,0,0,0,0,0,0,0,0,0},
        {0,0,3,3,0,0,0,3,3,0,0,0,3,3,0,0},
        {0,0,3,3,0,0,0,3,3,0,0,0,3,3,0,0},
        {0,0,0,0,0,3,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,3,3,3,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}
    },
    // Level 08:
    {
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,2,0},
        {3,3,0,0,0,0,0,0,3,3,3,0,0,0,0,0},
        {0,3,3,3,0,0,0,0,0,0,3,3,3,0,0,0},
        {0,0,0,3,3,3,0,0,0,0,0,0,3,3,3,0},
        {0,0,0,0,0,3,3,3,0,0,0,0,0,0,3,3},
        {0,0,0,0,0,0,0,3,3,3,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,3,3,3,0,0,0,0},
        {0,0,3,3,3,0,0,0,0,0,0,3,3,3,0,0},
        {0,0,0,0,3,3,3,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,3,3,3,0,0,0,0,0,0,0},
        {3,3,0,0,0,0,0,0,3,3,3,0,0,0,0,0},
        {0,3,3,3,0,0,0,0,0,0,3,3,3,0,0,0},
        {0,0,0,3,3,3,0,0,0,0,0,0,3,3,3,0},
        {0,0,0,0,0,3,3,3,0,0,0,0,0,0,3,3},
        {0,0,0,0,0,0,0,0,0,0,0,1,0,0,0,0}
    },
    // Level 09:
    {
        {3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3},
        {3,0,0,0,0,0,0,0,0,3,3,0,0,0,0,3},
        {3,0,2,0,0,0,0,0,0,3,0,0,0,3,0,3},
        {3,0,0,0,0,0,3,0,0,3,0,0,0,3,0,3},
        {3,0,0,0,0,0,3,0,0,0,0,0,3,3,0,3},
        {3,0,0,0,0,3,3,0,0,0,0,0,3,0,0,3},
        {3,0,0,0,0,3,0,0,0,3,0,0,3,0,0,3},
        {3,0,3,0,0,3,0,0,0,3,0,0,0,0,0,3},
        {3,0,3,0,0,0,0,0,3,3,0,0,0,0,0,3},
        {3,3,3,0,0,0,0,0,3,0,0,0,3,0,0,3},
        {3,3,0,0,0,3,0,0,3,0,0,0,3,0,0,3},
        {3,3,0,0,0,3,0,0,0,0,0,3,3,0,0,3},
        {3,0,0,0,3,3,0,0,0,0,0,3,0,0,0,3},
        {3,0,0,0,3,0,0,0,3,0,0,3,0,0,0,3},
        {3,0,0,0,3,0,0,0,3,0,0,0,0,0,0,3},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,0}
    },
    // Level 10:
    {
        {3,3,0,0,3,3,0,0,3,3,0,0,3,3,0,2},
        {3,3,0,0,3,3,0,0,3,3,0,0,3,3,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,3,3,0,0,3,3,0,0,3,3,0,0,3,3},
        {0,0,3,3,0,0,3,3,0,0,3,3,0,0,3,3},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {3,3,0,0,3,3,0,0,3,3,0,0,3,3,0,0},
        {3,3,0,0,3,3,0,0,3,3,0,0,3,3,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,3,3,0,0,3,3,0,0,3,3,0,0,3,3},
        {1,0,3,3,0,0,3,3,0,0,3,3,0,0,3,3},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}
    },
    // Level 11:
    {
        {3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3},
        {3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3},
        {3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3},
        {3,0,0,0,3,3,3,0,0,3,3,3,0,0,0,3},
        {3,0,0,0,3,0,0,0,0,0,0,3,0,0,0,3},
        {3,3,0,0,3,0,0,2,0,0,0,3,0,0,3,3},
        {0,3,0,0,3,3,3,3,3,3,3,3,0,0,3,0},
        {0,3,0,0,0,0,0,0,0,0,0,0,0,0,3,0},
        {0,3,0,0,0,0,0,0,0,0,0,0,0,0,3,0},
        {0,3,0,0,3,3,3,3,3,3,3,3,0,0,3,0},
        {0,3,0,0,3,0,0,0,0,0,0,3,0,0,3,0},
        {3,3,0,0,3,3,0,0,0,0,3,3,0,0,3,3},
        {3,0,0,0,0,3,0,1,0,0,3,0,0,0,0,3},
        {3,0,0,0,0,3,0,0,0,0,3,0,0,0,0,3},
        {3,0,0,0,0,3,0,0,0,0,3,0,0,0,0,3},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}
    },
    // Level 12:
    {
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,3,3,3,3,3,3,3,3,3,3,3,3,0,0},
        {0,0,0,0,3,0,0,0,0,0,0,0,0,0,0,0},
        {0,0,0,0,3,0,0,0,0,0,0,0,0,0,0,0},
        {3,3,0,0,3,0,0,3,3,3,3,3,3,3,3,3},
        {0,0,0,0,3,0,0,3,0,0,0,0,0,0,0,0},
        {0,0,0,0,3,0,0,3,0,0,0,0,0,0,0,0},
        {0,0,0,0,3,0,0,3,0,0,3,3,3,3,0,0},
        {0,0,0,0,3,0,0,3,0,0,3,0,0,0,0,0},
        {0,1,0,0,3,0,0,3,0,0,3,0,0,0,0,0},
        {0,0,0,0,3,0,0,3,0,0,3,0,0,3,3,3},
        {0,0,0,0,3,0,0,3,0,0,3,0,0,0,0,0},
        {0,0,0,0,3,0,0,0,0,0,3,0,0,0,0,0},
        {0,0,0,0,3,3,3,3,3,3,3,3,3,3,0,0},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,3,0,2}
    },
    //Level 13:
    {
        {3,3,3,3,3,3,3,3,3,3,3,3,3,0,1,3},
        {3,0,0,0,0,0,0,0,0,0,0,0,3,0,0,3},
        {3,0,0,0,0,0,0,0,0,0,0,0,3,0,0,3},
        {3,0,0,3,3,3,3,3,3,3,0,0,3,0,0,3},
        {3,0,0,3,0,0,0,0,0,3,0,0,3,0,0,3},
        {3,0,0,3,0,0,0,0,0,3,0,0,3,0,0,3},
        {3,0,0,3,0,0,3,0,0,3,0,0,3,0,0,3},
        {3,0,0,3,0,0,3,0,2,3,0,0,3,0,0,3},
        {3,0,0,3,0,0,3,3,3,3,0,0,3,0,0,3},
        {3,0,0,3,0,0,0,0,0,0,0,0,3,0,0,3},
        {3,0,0,3,0,0,0,0,0,0,0,0,3,0,0,3},
        {3,0,0,3,3,3,3,3,3,3,3,3,3,0,0,3},
        {3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3},
        {3,0,0,0,0,0,0,0,0,0,0,0,0,0,0,3},
        {3,3,3,3,3,3,3,3,3,3,3,3,3,3,3,3},
        {0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0}
    },
};

// Funktion zur Berechnung des Index in der Schlangenlinien-Reihenfolge
// Funktion zum Setzen der Matrixfarbe
void setMatrixColor(CRGB color) {
    fill_solid(leds, NUM_LEDS, color);
    FastLED.show();
}

// Tastendruck
void waitForAnyButton() {
    while (digitalRead(BUTTON_1) == HIGH && digitalRead(BUTTON_2) == HIGH &&
           digitalRead(BUTTON_3) == HIGH && digitalRead(BUTTON_4) == HIGH) {
        if (!olb_waitMs(100)) return;
    }
}

// Funktion zum Anzeigen der Farben, bis alle Buttons gleichzeitig gedrückt werden
void waitForAllButtons() {
    while (true) {
        if (olb_checkReturn()) return;
        // Matrix löschen
        fill_solid(leds, NUM_LEDS, CRGB::Black);

        if (digitalRead(BUTTON_4) == LOW) {
            // Unterer Rand einfärben
            for (int x = 0; x < 16; x++) {
                leds[olb_xy(15 - x, 15)] = buttonColors[3];
            }
        } 
        if (digitalRead(BUTTON_2) == LOW) {
            // Rechter Rand einfärben
            for (int y = 0; y < 16; y++) {
                leds[olb_xy(15, y)] = buttonColors[1];
            }
        } 
        if (digitalRead(BUTTON_1) == LOW) {
            // Linker Rand einfärben
            for (int y = 0; y < 16; y++) {
                leds[olb_xy(0, y)] = buttonColors[0];
            }
        } 
        if (digitalRead(BUTTON_3) == LOW) {
            // Oberer Rand einfärben
            for (int x = 0; x < 16; x++) {
                leds[olb_xy(15 - x, 0)] = buttonColors[2];
            }
        }

        FastLED.show();

        // Überprüfen, ob alle Buttons gleichzeitig gedrückt sind
        if (digitalRead(BUTTON_1) == LOW && digitalRead(BUTTON_2) == LOW &&
            digitalRead(BUTTON_3) == LOW && digitalRead(BUTTON_4) == LOW) {
            break;
        }

        if (!olb_waitMs(50)) return; // Entprellung der Buttons
    }
}

// Funktion zur Ausgabe des Matrix-Arrays auf die LED-Matrix
void displayMatrix() {
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 16; x++) {
            int index = olb_xy(15 - x, y);
            if (ledMatrix[x][y] == 0) {
                leds[index] = CRGB::Black;
            } else if (ledMatrix[x][y] == 1) {
                if ((speedX == 0.0) && (speedY == 0.0)) {
                    leds[index] = CRGB(0, 70, 0);   // dunkelgrün
                } else {
                    leds[index] = CRGB(0, 170, 0);  // hellgrün bei Bewegung
                }
            } else if (ledMatrix[x][y] == 2) {
                leds[index] = CRGB::Yellow;
            } else if (ledMatrix[x][y] == 3) {
                leds[index] = CRGB::Red;
            } else if (ledMatrix[x][y] == 4) {
                leds[index] = CRGB::Orange;
            } else if (ledMatrix[x][y] == 5) {
                leds[index] = CRGB::Coral;
            } else if (ledMatrix[x][y] == 6) {
                leds[index] = CRGB::White;
            } else if (ledMatrix[x][y] == 7) {
                leds[index] = CRGB::Blue;
            }
        }
    }
    
    FastLED.show();
}

void explodeAt(int x, int y, int colors[]) {
    for (int r = 0; r < 5; r++) {
        for (int dy = -r; dy <= r; dy++) {
            for (int dx = -r; dx <= r; dx++) {
                int newX = x + dx;
                int newY = y + dy;
                if (newX >= 0 && newX < 16 && newY >= 0 && newY < 16) {
                    int distance = abs(dx) + abs(dy);
                    if (distance <= r) {
                        ledMatrix[newX][newY] = colors[min(distance, 2)]; 
                    }
                }
            }
        }
        displayMatrix();
        if (!olb_waitMs(100)) return;
    }
  
    for (int i = 0; i < 256; i += 51) {
        for (int y = 0; y < 16; y++) {
            for (int x = 0; x < 16; x++) {
                ledMatrix[x][y] = 0;
            }
        }
        displayMatrix();
        if (!olb_waitMs(50)) return;
    }
  
    FastLED.clear();
    FastLED.show();
}

// Lädt einen Vollbild-Screen aus dem Flash (mit 15-x / 15-y Mapping wie im alten loadBMP)
void loadScreen(const uint8_t screen[16][16]) {
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 16; x++) {
            ledMatrix[x][y] = pgm_read_byte(&(screen[y][15 - x]));
        }
    }
}


// Lädt ein Level aus dem Flash (mit 15-x / 15-y Mapping wie im alten loadBMP)
void loadLevel(int levelIdx) {
    int idx = (levelIdx - 1) % 13; // <-- HIER: auf 13 geändert!
    if (idx < 0) idx = 0;
    
    for (int y = 0; y < 16; y++) {
        for (int x = 0; x < 16; x++) {
            uint8_t val = pgm_read_byte(&(LEVELS[idx][y][x]));
            ledMatrix[15 - x][15 - y] = val;
            if (val == 1) { // Spielpunkt
                posX = 15 - x;
                posY = 15 - y;
            } else if (val == 2) { // Snatch
                targetX = 15 - x;
                targetY = 15 - y;
            }
        }
    }
}

// dreht die Matrix / Level zufällig
void rotateMatrixRandom() {
    matrixRotation = random(4);
    int temp[16][16];
    float newPosX, newPosY;
    int newTargetX, newTargetY;

    for (int i = 0; i < matrixRotation; i++) {
        for (int y = 0; y < 16; y++) {
            for (int x = 0; x < 16; x++) {
                temp[x][15 - y] = ledMatrix[y][x];
            }
        }
        memcpy(ledMatrix, temp, sizeof(ledMatrix));

        newPosX = posY;
        newPosY = 15 - posX;
        posX = newPosX;
        posY = newPosY;

        newTargetX = targetY;
        newTargetY = 15 - targetX;
        targetX = newTargetX;
        targetY = newTargetY;
    }
}

// Funktion zur Aktualisierung der Position des Punkts
void updatePosition() {
    // Löschen der aktuellen Position
    int currentX = round(posX);
    int currentY = round(posY);
    ledMatrix[currentX][currentY] = 0;

    // Neue Position berechnen
    posX += speedX * 0.02; // 20 ms = 0.02 Sekunden
    posY += speedY * 0.02;

    // Begrenzung auf den Bereich der Matrix
    if (posX < 0) {
        posX = 0;
        speedX = 0;
    } else if (posX > 15) {
        posX = 15;
        speedX = 0;
    }

    if (posY < 0) {
        posY = 0;
        speedY = 0;
    } else if (posY > 15) {
        posY = 15;
        speedY = 0;
    }

    currentX = round(posX);
    currentY = round(posY);

    // Crash?
    if (ledMatrix[currentX][currentY] == 3) {
        // rote Explosion zeichnen
        int colors[3] = {2, 4, 3};
        explodeAt(currentX, currentY, colors);
        if (olb_returnRequested()) return;
        lives -= 1;
        if (lives == 0) {
            score = 0;
            loadScreen(SCREEN_GAMEOVER);
            displayMatrix();
            if (!olb_waitMs(500)) return;
            waitForAnyButton();
            if (olb_returnRequested()) return;
        }
        speedX = 0;
        speedY = 0;
        return;
    }

    // Neue Position setzen
    ledMatrix[currentX][currentY] = 1;

    // Wenn der gelbe Punkt den grünen Punkt erreicht, ein Punkt hinzufügen und neuen grünen Punkt setzen
    if (currentX == targetX && currentY == targetY) {
        score++;  // Punkt erhöhen
        // grüne Explosion 
        int colors[3] = {1, 5, 1};
        explodeAt(currentX, currentY, colors);
        if (olb_returnRequested()) return;
        speedX = 0;
        speedY = 0;
    }

    // Timer an der rotierten Seite
    int timer = int((millis() - startTime) / timerSpeed);
    for (int i = 0; i < timer; i++) {
        switch (matrixRotation) {
            case 0: ledMatrix[15 - i][0]  = 3; break; // oben, rechts nach links (vorher: unten)
            case 1: ledMatrix[0][i]     = 3; break; // links, oben nach unten (vorher: rechts)
            case 2: ledMatrix[i][15]    = 3; break; // unten, links nach rechts (vorher: oben)
            case 3: ledMatrix[15][15 - i] = 3; break; // rechts, unten nach oben (vorher: links)
        }
    }
    
    if (timer == 16) {
        // rote Explosion zeichnen
        int colors[3] = {2, 4, 3};
        explodeAt(currentX, currentY, colors);
        if (olb_returnRequested()) return;
        lives -= 1;
        if (lives == 0) {
            score = 0;
            loadScreen(SCREEN_GAMEOVER);            
            displayMatrix();
            if (!olb_waitMs(500)) return;
            waitForAnyButton();
            if (olb_returnRequested()) return;
        }
        speedX = 0;
        speedY = 0;
        startTime = millis();
    }

    // Matrix aktualisieren
    displayMatrix();
}

// Zeigt die Anschlüsse
void setupScreen() {
    loadScreen(SCREEN_SETUP);
    displayMatrix();
    FastLED.show();
    waitForAnyButton();
    if (olb_returnRequested()) return;
    FastLED.clear();
}

// zeigt vor jedem Level die Level-Nummer
void showLevel() {
    loadScreen(SCREEN_LEVEL);

    const int* digits[] = {digit_0, digit_1, digit_2, digit_3, digit_4, 
                           digit_5, digit_6, digit_7, digit_8, digit_9};
    
    int level = score + 1;
    int zehner = level / 10;
    int einser = level % 10;
    
    // Funktion zum Schreiben einer Ziffer
    auto writeDigit = [&](int digit, int xOffset) {
        const int* digitArray = digits[digit];
        for (int i = 0; i < 5; i++) {
            for (int j = 0; j < 4; j++) {
                ledMatrix[xOffset - j][9 + i] = (digitArray[i] & (0x80 >> j)) ? 2 : 0;
            }
        }
    };
    
    // Zehner und Einser schreiben
    if (zehner > 0) writeDigit(zehner, 12);
    writeDigit(einser, 6);

    displayMatrix();
    if (!olb_waitMs(500)) return;
    waitForAnyButton();
}

// zeigt die verbliebenen Leben
void showLives() {
    loadScreen(SCREEN_LIVES);

    for (int i = 0; i < lives; i++) {
        for (int j = 0; j < 2; j++) {
            for (int k = 0; k < 2; k++) {
                ledMatrix[4 + i * 3 + k][10 + j] = 1;
            }
        }
    }
    displayMatrix();
    if (!olb_waitMs(500)) return;
    waitForAnyButton();
}

void setupGame() {
    FastLED.setBrightness(BRIGHTNESS);

    pinMode(BUTTON_1, INPUT_PULLUP);
    pinMode(BUTTON_2, INPUT_PULLUP);
    pinMode(BUTTON_3, INPUT_PULLUP);
    pinMode(BUTTON_4, INPUT_PULLUP);

    memset(ledMatrix, 0, sizeof(ledMatrix));
    matrixRotation = 0;
    speedX = 0.0;
    speedY = 0.0;
    posX = 7.0;
    posY = 8.0;
    targetX = -1;
    targetY = -1;
    score = 0;
    lives = 3;
    timerSpeed = 3000;
    startTime = millis();

    setupScreen();
    if (olb_returnRequested()) return;

    waitForAllButtons();
}

void loopGame() {
    if (olb_checkReturn()) return;

    // Game over?
    if (lives == 0) {
        score = 0;
        lives = 3; 
    }

    // Level anzeigen
    showLevel();
    if (olb_returnRequested()) return;
    showLives();
    if (olb_returnRequested()) return;

    loadLevel(score + 1);
    rotateMatrixRandom();
    displayMatrix();
    if (!olb_waitMs(500)) return;

    int oldScore = score;
    int oldLives = lives;
    startTime = millis();

    int lastBtn1 = digitalRead(BUTTON_1);
    int lastBtn2 = digitalRead(BUTTON_2);
    int lastBtn3 = digitalRead(BUTTON_3);
    int lastBtn4 = digitalRead(BUTTON_4);

    unsigned long lastDebounceTime1 = 0;
    unsigned long lastDebounceTime2 = 0;
    unsigned long lastDebounceTime3 = 0;
    unsigned long lastDebounceTime4 = 0;
    const unsigned long DEBOUNCE_DELAY = 30; // 30 ms Sperrzeit laut TSD

    while (oldScore == score && oldLives == lives) {
        if (olb_checkReturn()) return;
        unsigned long currentMillis = millis();

        int btn1 = digitalRead(BUTTON_1);
        int btn2 = digitalRead(BUTTON_2);
        int btn3 = digitalRead(BUTTON_3);
        int btn4 = digitalRead(BUTTON_4);

        // Überprüfen auf Tastendruck (Flanke HIGH -> LOW) mit Entprell-Sperrzeit
        if (btn1 == LOW && lastBtn1 == HIGH && (currentMillis - lastDebounceTime1 > DEBOUNCE_DELAY)) {
            speedX -= SPEED_INCREMENT;
            lastDebounceTime1 = currentMillis;
        }
        if (btn2 == LOW && lastBtn2 == HIGH && (currentMillis - lastDebounceTime2 > DEBOUNCE_DELAY)) {
            speedX += SPEED_INCREMENT;
            lastDebounceTime2 = currentMillis;
        }
        if (btn3 == LOW && lastBtn3 == HIGH && (currentMillis - lastDebounceTime3 > DEBOUNCE_DELAY)) {
            speedY += SPEED_INCREMENT;
            lastDebounceTime3 = currentMillis;
        }
        if (btn4 == LOW && lastBtn4 == HIGH && (currentMillis - lastDebounceTime4 > DEBOUNCE_DELAY)) {
            speedY -= SPEED_INCREMENT;
            lastDebounceTime4 = currentMillis;
        }

        lastBtn1 = btn1;
        lastBtn2 = btn2;
        lastBtn3 = btn3;
        lastBtn4 = btn4;
        
        // Position aktualisieren und Matrix neu zeichnen
        updatePosition();
        if (olb_returnRequested()) return;

        if (!olb_waitMs(20)) return; // Überprüfung alle 20 ms
    }
}

} // namespace game_Lux



// ============================================================================
// MazeRace - namespace game_MazeRace
// ============================================================================
namespace game_MazeRace {

// Name: MazeRace
// ============================================================================
// openLUXbox - MazeRace
// Board-Treiber: NodeMCU 1.0 (ESP-12E Module)
// ============================================================================


// ============================================================================
// HARDWARE- & DISPLAY-KONFIGURATION (gemäß TSD)
// ============================================================================
static const auto LED_PIN = D4;
static const auto MATRIX_WIDTH = 16;
static const auto MATRIX_HEIGHT = 16;
static const auto NUM_LEDS = (MATRIX_WIDTH * MATRIX_HEIGHT);

// Taster-Pins (mit internem Pullup)
static const auto PIN_D1 = D1;
static const auto PIN_D2 = D2;
static const auto PIN_D5 = D5;
static const auto PIN_D6 = D6;

static const auto BTN_UP = PIN_D6;
static const auto BTN_DOWN = PIN_D1;
static const auto BTN_LEFT = PIN_D5;
static const auto BTN_RIGHT = PIN_D2;


// ============================================================================
// ANPASSBARE SPIELPARAMETER
// ============================================================================
const unsigned long INITIAL_TIME_MS            = 25000UL;  // Start-Zeit (30 Sek.)
const unsigned long TIME_REDUCTION_MS          = 1000UL;   // Zeitabzug pro Level
const unsigned long MIN_TIME_LIMIT_MS          = 7000UL;   // Mindestzeit

const unsigned long INITIAL_ROTATE_INTERVAL_MS = 6000UL;   // Start Rotations-Intervall
const unsigned long ROTATE_REDUCTION_MS        = 400UL;    // Verkürzung pro Level
const unsigned long MIN_ROTATE_INTERVAL_MS     = 4000UL;   // Kürzestes Intervall
const unsigned long ROTATE_FADE_OUT_MS         = 1000UL;   // Fade-Out
const unsigned long ROTATE_FADE_IN_MS          = 1000UL;   // Fade-In

// Crash-Phasen-Timing
const unsigned long CRASH_FLASH_MS             = 70UL;     // Kurzer greller Blitz der Wände
const unsigned long CRASH_BLACK_MS             = 250UL;    // Komplett schwarz
const unsigned long CRASH_PAUSE_MS             = 130UL;    // Kurze Pause im Dunkeln vor Wiederkehr
const unsigned long CRASH_TOTAL_MS             = (CRASH_FLASH_MS + CRASH_BLACK_MS + CRASH_PAUSE_MS);

// Schwierigkeits-Progression
const uint8_t       LEVELS_PER_DIFFICULTY_STEP = 1;        // Alle 2 Level steigt die Labyrinthkomplexität
const uint8_t       DIFFICULTY_RAMP_STEPS      = 2;        // Zusätzliche Pfadlänge pro Stufe

const float         PULSE_FREQ_HZ              = 3.0f;     // Pulsieren Spieler
const uint8_t       PULSE_BRIGHT_MIN           = 130;
const uint8_t       PULSE_BRIGHT_MAX           = 255;

// Farbpalette
const CRGB COLOR_BG          = CRGB(2, 4, 10);
const CRGB COLOR_WALL        = CRGB(12, 38, 110);
const CRGB COLOR_WALL_CRASH  = CRGB(240, 240, 240);
const CRGB COLOR_TIMER_FULL  = CRGB(60, 60, 60);
const CRGB COLOR_TIMER_EMPTY = CRGB(0, 0, 0);
const CRGB COLOR_EXIT        = CRGB(0, 230, 255);
const CRGB COLOR_PLAYER      = CRGB(255, 200, 0);

// ============================================================================
// STATUSMASCHINE & DATENTYPEN
// ============================================================================
enum GameState {
  STATE_INTRO,
  STATE_PLAYING,
  STATE_CRASH_FREEZE,
  STATE_ROTATING,
  STATE_LEVEL_CLEAR,
  STATE_GAME_OVER,
  STATE_SCORE_DISPLAY
};

GameState currentState = STATE_INTRO;

enum CellType : uint8_t {
  CELL_CORRIDOR = 0,
  CELL_WALL     = 1,
  CELL_TIMER    = 2,
  CELL_EXIT     = 3
};

CellType grid[MATRIX_WIDTH][MATRIX_HEIGHT];

int8_t playerX = 0;
int8_t playerY = 0;
int8_t startX  = 0;
int8_t startY  = 0;
int8_t exitX   = 0;
int8_t exitY   = 0;
bool   playerHasLeftStart = false;

unsigned long levelStartTime = 0;
unsigned long levelTotalDuration = 0;
unsigned long levelElapsedMs = 0;
unsigned long stateEnterTime = 0;

unsigned long nextRotateCountdown = 0;
uint8_t rotationPhase = 0;
uint8_t rotationAngle = 0;

uint16_t currentLevel = 1;

// Mini-Font (3x5)
const uint8_t PROGMEM FONT_3X5[][3] = {
  {0x1F, 0x11, 0x1F}, // 0
  {0x00, 0x1F, 0x00}, // 1
  {0x1D, 0x15, 0x17}, // 2
  {0x15, 0x15, 0x1F}, // 3
  {0x07, 0x04, 0x1F}, // 4
  {0x17, 0x15, 0x1D}, // 5
  {0x1F, 0x15, 0x1D}, // 6
  {0x01, 0x01, 0x1F}, // 7
  {0x1F, 0x15, 0x1F}, // 8
  {0x17, 0x15, 0x1F}, // 9
  {0x04, 0x04, 0x04}, // - (10)
  {0x1F, 0x06, 0x1F}, // M (11)
  {0x1E, 0x05, 0x1E}, // A (12)
  {0x19, 0x15, 0x13}, // Z (13)
  {0x1F, 0x15, 0x11}, // E (14)
  {0x1F, 0x09, 0x16}, // R (15)
  {0x0E, 0x11, 0x11}  // C (16)
};

// ============================================================================
// PROTOTYPEN
// ============================================================================
void updateButtons();
bool anyButtonPressed();
void clearButtonPresses();
void seedRandomGenerator();
int getShortestPath(int8_t sX, int8_t sY, int8_t eX, int8_t eY, CellType m[MATRIX_WIDTH][MATRIX_HEIGHT]);
void generateMazeForLevel(uint16_t lvl);
void generateDecorativeMaze();
void rotateGrid(uint8_t steps);
void drawChar3x5(char c, int startX, int startY, CRGB color);
void drawChar3x5Gradient(char c, int startX, int startY, uint8_t alpha);
void renderGame(uint8_t brightnessFactor = 255, bool flashWallsWhite = false);
void startLevel(uint16_t lvl);

// ============================================================================
// HARDWARE-INDEXIERUNG (gemäß TSD)
// ============================================================================
// ============================================================================
// BUTTON-HANDLING
// ============================================================================
struct Button {
  uint8_t pin;
  bool lastReading;
  bool state;
  unsigned long lastDebounceTime;
  bool wasPressed;
};

Button buttons[4] = {
  {BTN_UP,    HIGH, HIGH, 0, false},
  {BTN_DOWN,  HIGH, HIGH, 0, false},
  {BTN_LEFT,  HIGH, HIGH, 0, false},
  {BTN_RIGHT, HIGH, HIGH, 0, false}
};

const unsigned long DEBOUNCE_DELAY = 30; // 30ms Sperrzeit laut TSD

void updateButtons() {
  unsigned long now = millis();
  for (int i = 0; i < 4; i++) {
    bool reading = digitalRead(buttons[i].pin);
    if (reading != buttons[i].lastReading) {
      buttons[i].lastDebounceTime = now;
    }
    if ((now - buttons[i].lastDebounceTime) > DEBOUNCE_DELAY) {
      if (reading != buttons[i].state) {
        buttons[i].state = reading;
        if (buttons[i].state == LOW) {
          buttons[i].wasPressed = true;
        }
      }
    }
    buttons[i].lastReading = reading;
  }
}

bool anyButtonPressed() {
  for (int i = 0; i < 4; i++) {
    if (buttons[i].wasPressed) return true;
  }
  return false;
}

void clearButtonPresses() {
  for (int i = 0; i < 4; i++) {
    buttons[i].wasPressed = false;
  }
}

// ============================================================================
// ZUFALLSGENERATOR
// ============================================================================
void seedRandomGenerator() {
  uint32_t seed = ESP.random();
  seed ^= micros();
  seed ^= ((uint32_t)analogRead(A0) << 16);
  randomSeed(seed);
}

// ============================================================================
// LABYRINTH-GENERATOR & BFS
// ============================================================================
int getShortestPath(int8_t sX, int8_t sY, int8_t eX, int8_t eY, CellType m[MATRIX_WIDTH][MATRIX_HEIGHT]) {
  int8_t dist[MATRIX_WIDTH][MATRIX_HEIGHT];
  for (int y = 0; y < MATRIX_HEIGHT; y++) {
    for (int x = 0; x < MATRIX_WIDTH; x++) {
      dist[x][y] = -1;
    }
  }

  uint8_t qX[256];
  uint8_t qY[256];
  uint8_t head = 0, tail = 0;

  dist[sX][sY] = 0;
  qX[head] = sX;
  qY[head] = sY;
  head++;

  const int8_t dx[] = { 0, 0, -1, 1 };
  const int8_t dy[] = { -1, 1, 0, 0 };

  while (head != tail) {
    uint8_t cx = qX[tail];
    uint8_t cy = qY[tail];
    tail++;

    if (cx == eX && cy == eY) {
      return dist[cx][cy];
    }

    for (int d = 0; d < 4; d++) {
      int nx = cx + dx[d];
      int ny = cy + dy[d];

      if (nx >= 0 && nx < MATRIX_WIDTH && ny >= 0 && ny < MATRIX_HEIGHT) {
        if (m[nx][ny] != CELL_WALL && m[nx][ny] != CELL_TIMER && dist[nx][ny] == -1) {
          dist[nx][ny] = dist[cx][cy] + 1;
          qX[head] = nx;
          qY[head] = ny;
          head++;
        }
      }
    }
  }
  return -1;
}

void generateMazeForLevel(uint16_t lvl) {
  int targetPathLen = 8 + (lvl * 2);
  if (targetPathLen > 55) targetPathLen = 55;

  for (int y = 0; y < MATRIX_HEIGHT; y++) {
    for (int x = 0; x < MATRIX_WIDTH; x++) {
      grid[x][y] = CELL_WALL;
    }
  }
  for (int x = 0; x < MATRIX_WIDTH; x++) {
    grid[x][0] = CELL_TIMER;
  }

  startX = (random(0, 2) == 0) ? 7 : 8;
  startY = 0;

  uint8_t stX[128];
  uint8_t stY[128];
  int top = 0;

  int rootX = (startX % 2 != 0) ? startX : startX - 1;
  grid[rootX][1] = CELL_CORRIDOR;
  stX[top] = rootX;
  stY[top] = 1;

  grid[startX][1] = CELL_CORRIDOR;

  while (top >= 0) {
    if ((top & 0x0F) == 0) {
      yield();
      if (olb_checkReturn()) return;
    }

    uint8_t cx = stX[top];
    uint8_t cy = stY[top];

    int8_t dirs[4][2] = {{0, -2}, {0, 2}, {-2, 0}, {2, 0}};
    for (int i = 0; i < 4; i++) {
      int r = random(i, 4);
      int8_t tx = dirs[i][0]; int8_t ty = dirs[i][1];
      dirs[i][0] = dirs[r][0]; dirs[i][1] = dirs[r][1];
      dirs[r][0] = tx; dirs[r][1] = ty;
    }

    bool found = false;
    for (int d = 0; d < 4; d++) {
      int nx = cx + dirs[d][0];
      int ny = cy + dirs[d][1];

      if (nx >= 1 && nx < MATRIX_WIDTH && ny >= 1 && ny < MATRIX_HEIGHT) {
        if (grid[nx][ny] == CELL_WALL) {
          grid[cx + (dirs[d][0] / 2)][cy + (dirs[d][1] / 2)] = CELL_CORRIDOR;
          grid[nx][ny] = CELL_CORRIDOR;
          top++;
          stX[top] = nx;
          stY[top] = ny;
          found = true;
          break;
        }
      }
    }

    if (!found) {
      top--;
    }
  }

  int8_t dist[MATRIX_WIDTH][MATRIX_HEIGHT];
  for (int y = 0; y < MATRIX_HEIGHT; y++) {
    for (int x = 0; x < MATRIX_WIDTH; x++) {
      dist[x][y] = -1;
    }
  }

  uint8_t qX[256];
  uint8_t qY[256];
  uint8_t head = 0, tail = 0;

  dist[startX][1] = 1;
  qX[head] = startX;
  qY[head] = 1;
  head++;

  const int8_t dx[] = { 0, 0, -1, 1 };
  const int8_t dy[] = { -1, 1, 0, 0 };

  while (head != tail) {
    uint8_t cx = qX[tail];
    uint8_t cy = qY[tail];
    tail++;

    for (int d = 0; d < 4; d++) {
      int nx = cx + dx[d];
      int ny = cy + dy[d];

      if (nx >= 0 && nx < MATRIX_WIDTH && ny >= 1 && ny < MATRIX_HEIGHT) {
        if (grid[nx][ny] == CELL_CORRIDOR && dist[nx][ny] == -1) {
          dist[nx][ny] = dist[cx][cy] + 1;
          qX[head] = nx;
          qY[head] = ny;
          head++;
        }
      }
    }
  }

  int bestDiff = 999;
  int bestExX = -1;
  int bestExY = -1;

  for (int y = 2; y < MATRIX_HEIGHT; y++) {
    if (grid[1][y] == CELL_CORRIDOR && dist[1][y] > 0) {
      int dDiff = abs(dist[1][y] - targetPathLen);
      if (dDiff < bestDiff) {
        bestDiff = dDiff;
        bestExX = 0;
        bestExY = y;
      }
    }
    if (grid[14][y] == CELL_CORRIDOR && dist[14][y] > 0) {
      int dDiff = abs(dist[14][y] - targetPathLen);
      if (dDiff < bestDiff) {
        bestDiff = dDiff;
        bestExX = 15;
        bestExY = y;
      }
    }
  }

  for (int x = 1; x < MATRIX_WIDTH - 1; x++) {
    if (grid[x][14] == CELL_CORRIDOR && dist[x][14] > 0) {
      int dDiff = abs(dist[x][14] - targetPathLen);
      if (dDiff < bestDiff) {
        bestDiff = dDiff;
        bestExX = x;
        bestExY = 15;
      }
    }
  }

  if (bestExX == -1) {
    for (int y = 5; y < MATRIX_HEIGHT; y++) {
      for (int x = 0; x < MATRIX_WIDTH; x++) {
        if (grid[x][y] == CELL_CORRIDOR && dist[x][y] > 0) {
          int dDiff = abs(dist[x][y] - targetPathLen);
          if (dDiff < bestDiff) {
            bestDiff = dDiff;
            bestExX = x;
            bestExY = y;
          }
        }
      }
    }
  }

  exitX = bestExX;
  exitY = bestExY;
  grid[exitX][exitY] = CELL_EXIT;

  int loops = max(1, 4 - (lvl / 3));
  for (int i = 0; i < loops; i++) {
    int rx = random(2, 14);
    int ry = random(2, 14);
    if (grid[rx][ry] == CELL_WALL) {
      if ((grid[rx - 1][ry] == CELL_CORRIDOR && grid[rx + 1][ry] == CELL_CORRIDOR) ||
          (grid[rx][ry - 1] == CELL_CORRIDOR && grid[rx][ry + 1] == CELL_CORRIDOR)) {
        grid[rx][ry] = CELL_CORRIDOR;
      }
    }
  }

  playerX = startX;
  playerY = startY;
  playerHasLeftStart = false;
}

// Generiert ein volles 16x16 Labyrinth rein für Menü-/Score-Hintergründe
void generateDecorativeMaze() {
  for (int y = 0; y < MATRIX_HEIGHT; y++) {
    for (int x = 0; x < MATRIX_WIDTH; x++) {
      grid[x][y] = CELL_WALL;
    }
  }

  uint8_t stX[128];
  uint8_t stY[128];
  int top = 0;

  grid[1][1] = CELL_CORRIDOR;
  stX[top] = 1;
  stY[top] = 1;

  while (top >= 0) {
    if ((top & 0x0F) == 0) {
      yield();
      if (olb_checkReturn()) return;
    }

    uint8_t cx = stX[top];
    uint8_t cy = stY[top];

    int8_t dirs[4][2] = {{0, -2}, {0, 2}, {-2, 0}, {2, 0}};
    for (int i = 0; i < 4; i++) {
      int r = random(i, 4);
      int8_t tx = dirs[i][0]; int8_t ty = dirs[i][1];
      dirs[i][0] = dirs[r][0]; dirs[i][1] = dirs[r][1];
      dirs[r][0] = tx; dirs[r][1] = ty;
    }

    bool found = false;
    for (int d = 0; d < 4; d++) {
      int nx = cx + dirs[d][0];
      int ny = cy + dirs[d][1];

      if (nx >= 1 && nx < MATRIX_WIDTH && ny >= 1 && ny < MATRIX_HEIGHT) {
        if (grid[nx][ny] == CELL_WALL) {
          grid[cx + (dirs[d][0] / 2)][cy + (dirs[d][1] / 2)] = CELL_CORRIDOR;
          grid[nx][ny] = CELL_CORRIDOR;
          top++;
          stX[top] = nx;
          stY[top] = ny;
          found = true;
          break;
        }
      }
    }

    if (!found) {
      top--;
    }
  }
}

// ============================================================================
// DREHUNG DES SPIELFELDS
// ============================================================================
void rotateGrid(uint8_t steps) {
  for (int s = 0; s < steps; s++) {
    CellType temp[MATRIX_WIDTH][MATRIX_HEIGHT];
    for (int y = 0; y < MATRIX_HEIGHT; y++) {
      for (int x = 0; x < MATRIX_WIDTH; x++) {
        temp[15 - y][x] = grid[x][y];
      }
    }
    for (int y = 0; y < MATRIX_HEIGHT; y++) {
      for (int x = 0; x < MATRIX_WIDTH; x++) {
        grid[x][y] = temp[x][y];
      }
    }

    int8_t oldPX = playerX;
    int8_t oldPY = playerY;
    playerX = 15 - oldPY;
    playerY = oldPX;

    int8_t oldSX = startX;
    int8_t oldSY = startY;
    startX = 15 - oldSY;
    startY = oldSX;

    int8_t oldEX = exitX;
    int8_t oldEY = exitY;
    exitX = 15 - oldEY;
    exitY = oldEX;
  }
}

// ============================================================================
// MINISCHRIFT RENDERER (3x5)
// ============================================================================
void drawChar3x5(char c, int startX, int startY, CRGB color) {
  uint8_t glyphIndex = 0;
  if (c >= '0' && c <= '9') glyphIndex = c - '0';
  else if (c == '-') glyphIndex = 10;
  else if (c == 'M') glyphIndex = 11;
  else if (c == 'A') glyphIndex = 12;
  else if (c == 'Z') glyphIndex = 13;
  else if (c == 'E') glyphIndex = 14;
  else if (c == 'R') glyphIndex = 15;
  else if (c == 'C') glyphIndex = 16;
  else return;

  for (int col = 0; col < 3; col++) {
    uint8_t colBits = pgm_read_byte(&(FONT_3X5[glyphIndex][col]));
    for (int row = 0; row < 5; row++) {
      if (colBits & (1 << row)) {
        int x = startX + col;
        int y = startY + row;
        if (x >= 0 && x < MATRIX_WIDTH && y >= 0 && y < MATRIX_HEIGHT) {
          leds[olb_xy(x, y)] = color;
        }
      }
    }
  }
}

// Rendert Zeichen mit diagonalem Verlauf (Gelb -> Wand-Blau) und Helligkeits-Fading
void drawChar3x5Gradient(char c, int startX, int startY, uint8_t alpha) {
  if (alpha == 0) return;

  uint8_t glyphIndex = 0;
  if (c >= '0' && c <= '9') glyphIndex = c - '0';
  else if (c == '-') glyphIndex = 10;
  else if (c == 'M') glyphIndex = 11;
  else if (c == 'A') glyphIndex = 12;
  else if (c == 'Z') glyphIndex = 13;
  else if (c == 'E') glyphIndex = 14;
  else if (c == 'R') glyphIndex = 15;
  else if (c == 'C') glyphIndex = 16;
  else return;

  for (int col = 0; col < 3; col++) {
    uint8_t colBits = pgm_read_byte(&(FONT_3X5[glyphIndex][col]));
    for (int row = 0; row < 5; row++) {
      if (colBits & (1 << row)) {
        int x = startX + col;
        int y = startY + row;
        if (x >= 0 && x < MATRIX_WIDTH && y >= 0 && y < MATRIX_HEIGHT) {
          // Diagonale Position (0 bis 30)
          uint8_t diagFrac = ((x + y) * 255) / 30;
          CRGB gradColor = blend(COLOR_PLAYER, COLOR_WALL, diagFrac);
          gradColor.nscale8_video(alpha);

          // Subtraktives/Additives Mischen über das Hintergrund-Labyrinth
          leds[olb_xy(x, y)] = blend(leds[olb_xy(x, y)], gradColor, alpha);
        }
      }
    }
  }
}

// ============================================================================
// RENDERING
// ============================================================================
void renderGame(uint8_t brightnessFactor, bool flashWallsWhite) {
  CRGB wColor = flashWallsWhite ? COLOR_WALL_CRASH : COLOR_WALL;

  for (int y = 0; y < MATRIX_HEIGHT; y++) {
    for (int x = 0; x < MATRIX_WIDTH; x++) {
      CRGB color;
      switch (grid[x][y]) {
        case CELL_WALL:
          color = wColor;
          break;
        case CELL_EXIT:
          color = COLOR_EXIT;
          break;
        default:
          color = COLOR_BG;
          break;
      }
      leds[olb_xy(x, y)] = color;
    }
  }

  // Timer-Linie rendern
  float timeFraction = 1.0f - ((float)levelElapsedMs / (float)levelTotalDuration);
  if (timeFraction < 0.0f) timeFraction = 0.0f;
  if (timeFraction > 1.0f) timeFraction = 1.0f;
  float activeSegments = timeFraction * 8.0f;

  int timerPixelIndex = 0;
  for (int y = 0; y < MATRIX_HEIGHT; y++) {
    for (int x = 0; x < MATRIX_WIDTH; x++) {
      if (grid[x][y] == CELL_TIMER) {
        if (x == playerX && y == playerY && !playerHasLeftStart) {
          timerPixelIndex++;
          continue;
        }

        int distFromCenter = timerPixelIndex;
        if (distFromCenter >= 8) distFromCenter = 15 - distFromCenter;
        distFromCenter = 7 - distFromCenter;

        CRGB tColor;
        if ((float)distFromCenter + 1.0f <= activeSegments) {
          tColor = COLOR_TIMER_FULL;
        } else if ((float)distFromCenter < activeSegments) {
          float subFade = activeSegments - (float)distFromCenter;
          tColor = blend(wColor, COLOR_TIMER_FULL, (uint8_t)(subFade * 255));
        } else {
          tColor = wColor;
        }

        leds[olb_xy(x, y)] = tColor;
        timerPixelIndex++;
      }
    }
  }

  // Ausgang pulsieren lassen
  uint8_t exitPulse = beatsin8(120, 180, 255);
  leds[olb_xy(exitX, exitY)] = COLOR_EXIT;
  leds[olb_xy(exitX, exitY)].nscale8_video(exitPulse);

  // Spielfigur
  uint8_t pulse = beatsin8((uint16_t)(PULSE_FREQ_HZ * 60.0f), PULSE_BRIGHT_MIN, PULSE_BRIGHT_MAX);
  CRGB pColor = COLOR_PLAYER;
  pColor.nscale8_video(pulse);
  leds[olb_xy(playerX, playerY)] = pColor;

  if (brightnessFactor < 255) {
    for (int i = 0; i < NUM_LEDS; i++) {
      leds[i].nscale8_video(brightnessFactor);
    }
  }
}

// ============================================================================
// LEVEL START
// ============================================================================
void startLevel(uint16_t lvl) {
  currentLevel = lvl;

  levelTotalDuration = INITIAL_TIME_MS;
  if ((unsigned long)(lvl - 1) * TIME_REDUCTION_MS < INITIAL_TIME_MS - MIN_TIME_LIMIT_MS) {
    levelTotalDuration -= (lvl - 1) * TIME_REDUCTION_MS;
  } else {
    levelTotalDuration = MIN_TIME_LIMIT_MS;
  }

  nextRotateCountdown = INITIAL_ROTATE_INTERVAL_MS;
  if ((unsigned long)(lvl - 1) * ROTATE_REDUCTION_MS < INITIAL_ROTATE_INTERVAL_MS - MIN_ROTATE_INTERVAL_MS) {
    nextRotateCountdown -= (lvl - 1) * ROTATE_REDUCTION_MS;
  } else {
    nextRotateCountdown = MIN_ROTATE_INTERVAL_MS;
  }

  generateMazeForLevel(lvl);

  uint8_t initialRotation = random(0, 4);
  if (initialRotation > 0) {
    rotateGrid(initialRotation);
  }

  levelElapsedMs = 0;
  levelStartTime = millis();
  currentState = STATE_PLAYING;
}

// ============================================================================
// SETUP
// ============================================================================
void setupGame() {
  pinMode(BTN_UP,    INPUT_PULLUP);
  pinMode(BTN_DOWN,  INPUT_PULLUP);
  pinMode(BTN_LEFT,  INPUT_PULLUP);
  pinMode(BTN_RIGHT, INPUT_PULLUP);

  FastLED.setMaxPowerInVoltsAndMilliamps(5, 900);
  FastLED.setBrightness(51); // 20% Helligkeit gemäß TSD

  // oLb Startanimation
  // 1 Sekunde Pause nach olb_init

  FastLED.clear();
  FastLED.show();
  if (!olb_waitMs(1000)) return;

  seedRandomGenerator();
  generateDecorativeMaze();
  if (olb_returnRequested()) return;

  currentLevel = 0;
  levelElapsedMs = 0;
  playerHasLeftStart = false;
  for (int i = 0; i < 4; i++) {
    buttons[i].lastReading = HIGH;
    buttons[i].state = HIGH;
    buttons[i].lastDebounceTime = millis();
    buttons[i].wasPressed = false;
  }
  currentState = STATE_INTRO;
  stateEnterTime = millis();
}

// ============================================================================
// LOOP
// ============================================================================
void loopGame() {
  if (olb_checkReturn()) return;
  yield();
  updateButtons();
  unsigned long now = millis();

  switch (currentState) {
    case STATE_INTRO: {
      // 1. Hintergrund zeichnen: Labyrinth-Wände in COLOR_BG, Wege schwarz
      for (int y = 0; y < MATRIX_HEIGHT; y++) {
        for (int x = 0; x < MATRIX_WIDTH; x++) {
          leds[olb_xy(x, y)] = (grid[x][y] == CELL_WALL) ? COLOR_BG : CRGB::Black;
        }
      }

      // 2. 1 Sekunde stehen lassen, danach abblenden bis auf Schwarz und wieder aufblenden
      unsigned long cycle = (now - stateEnterTime) % 2000UL; // 3-Sekunden-Zyklus
      uint8_t alpha = 255;
      if (cycle >= 1000UL) {
        // 1000ms bis 3000ms: Cosinus-Welle von 255 nach 0 und zurück nach 255
        alpha = (cos8((uint8_t)(((cycle - 1000UL) * 256UL) / 1000UL)) + 1) / 2; // sanfte Kurve 255 -> 0 -> 255
      }

      // 3. Titel mit Farbverlauf Gelb -> Blau rendern
      drawChar3x5Gradient('M', 1, 2, alpha);
      drawChar3x5Gradient('A', 5, 2, alpha);
      drawChar3x5Gradient('Z', 9, 2, alpha);
      drawChar3x5Gradient('E', 13, 2, alpha);

      drawChar3x5Gradient('R', 1, 9, alpha);
      drawChar3x5Gradient('A', 5, 9, alpha);
      drawChar3x5Gradient('C', 9, 9, alpha);
      drawChar3x5Gradient('E', 13, 9, alpha);

      FastLED.show();

      if (anyButtonPressed()) {
        seedRandomGenerator();
        clearButtonPresses();
        startLevel(1);
      }
      break;
    }

    case STATE_PLAYING: {
      levelElapsedMs = now - levelStartTime;
      if (levelElapsedMs >= levelTotalDuration) {
        stateEnterTime = now;
        currentState = STATE_GAME_OVER;
        break;
      }

      if (levelElapsedMs >= nextRotateCountdown) {
        rotationAngle = random(1, 4);
        rotationPhase = 0;
        stateEnterTime = now;
        clearButtonPresses();
        currentState = STATE_ROTATING;
        break;
      }

      int8_t moveX = 0;
      int8_t moveY = 0;

      if (buttons[0].wasPressed) { moveY = -1; }      // BTN_UP
      else if (buttons[1].wasPressed) { moveY = 1; }  // BTN_DOWN
      else if (buttons[2].wasPressed) { moveX = -1; } // BTN_LEFT
      else if (buttons[3].wasPressed) { moveX = 1; }  // BTN_RIGHT
      clearButtonPresses();

      if (moveX != 0 || moveY != 0) {
        int8_t targetX = playerX + moveX;
        int8_t targetY = playerY + moveY;

        if (targetX < 0 || targetX >= MATRIX_WIDTH || targetY < 0 || targetY >= MATRIX_HEIGHT) {
          stateEnterTime = now;
          currentState = STATE_CRASH_FREEZE;
          break;
        }

        CellType targetCell = grid[targetX][targetY];

        if (targetCell == CELL_WALL || targetCell == CELL_TIMER) {
          stateEnterTime = now;
          currentState = STATE_CRASH_FREEZE;
          break;
        }

        playerX = targetX;
        playerY = targetY;
        playerHasLeftStart = true;

        if (playerX == exitX && playerY == exitY) {
          stateEnterTime = now;
          currentState = STATE_LEVEL_CLEAR;
          break;
        }
      }

      renderGame(255, false);
      FastLED.show();
      break;
    }

    case STATE_CRASH_FREEZE: {
      clearButtonPresses();
      unsigned long freezeElapsed = now - stateEnterTime;

      if (freezeElapsed < CRASH_FLASH_MS) {
        renderGame(255, true);
        FastLED.show();
      } else if (freezeElapsed < CRASH_TOTAL_MS) {
        FastLED.clear();
        FastLED.show();
      } else {
        levelStartTime += CRASH_TOTAL_MS;

        unsigned long currentElapsed = now - levelStartTime;
        if (nextRotateCountdown <= currentElapsed + 3000UL) {
          nextRotateCountdown = currentElapsed + 3000UL;
        }

        playerX = startX;
        playerY = startY;
        playerHasLeftStart = false;
        clearButtonPresses();

        renderGame(255, false);
        FastLED.show();

        currentState = STATE_PLAYING;
      }
      break;
    }

    case STATE_ROTATING: {
      clearButtonPresses();
      unsigned long rotElapsed = now - stateEnterTime;

      if (rotationPhase == 0) {
        if (rotElapsed < ROTATE_FADE_OUT_MS) {
          uint8_t factor = 255 - (uint8_t)((rotElapsed * 255) / ROTATE_FADE_OUT_MS);
          renderGame(factor, false);
          FastLED.show();
        } else {
          rotateGrid(rotationAngle);
          rotationPhase = 1;
          stateEnterTime = now;
        }
      } else {
        if (rotElapsed < ROTATE_FADE_IN_MS) {
          uint8_t factor = (uint8_t)((rotElapsed * 255) / ROTATE_FADE_IN_MS);
          renderGame(factor, false);
          FastLED.show();
        } else {
          levelStartTime += (ROTATE_FADE_OUT_MS + ROTATE_FADE_IN_MS);
          nextRotateCountdown = (now - levelStartTime) + INITIAL_ROTATE_INTERVAL_MS;
          clearButtonPresses();
          currentState = STATE_PLAYING;
        }
      }
      break;
    }

    case STATE_LEVEL_CLEAR: {
      clearButtonPresses();
      unsigned long animElapsed = now - stateEnterTime;
      const unsigned long ANIM_DURATION = 300UL;

      if (animElapsed < ANIM_DURATION) {
        FastLED.clear();

        // 1. Zuerst das Spielfeld als Basis rendern (Wände, Timer etc.)
        renderGame(255, false);

        // Fortschritt: 0.0f (Start) bis 1.0f (vollständig aufgesaugt)
        float progress = (float)animElapsed / (float)ANIM_DURATION;
        
        // Kollaps-Horizont zieht sich von außen (max Distanz ~32) zum Ausgang zusammen
        int collapseRadius = (int)((1.0f - progress) * 28.0f);

        // 2. Pixel außerhalb des aktuellen Horizonts verschlucken (schwarz)
        // Pixel kurz vor dem Verschlucken werden zum Ausgang hin heller/cyan verzerrt
        for (int y = 0; y < MATRIX_HEIGHT; y++) {
          for (int x = 0; x < MATRIX_WIDTH; x++) {
            int dist = abs(x - exitX) + abs(y - exitY); // Manhattan-Distanz zum Ausgang

            if (dist > collapseRadius) {
              leds[olb_xy(x, y)] = CRGB::Black; // Bereits aufgesaugt
            } else if (dist == collapseRadius && collapseRadius > 0) {
              // Der "Ereignishorizont": Rand leuchtet beim Ansaugen hell in Exit-Farbe
              leds[olb_xy(x, y)] = blend(leds[olb_xy(x, y)], COLOR_EXIT, 180);
            }
          }
        }

        // 3. Strudel-/Ansaug-Effekt: Gelegentliche Energiefunken, die in den Ausgang rasen
        for (int i = 0; i < 4; i++) {
          if (collapseRadius > 1) {
            float sparkDist = (float)collapseRadius * ((float)random8(30, 95) / 100.0f);
            int sx = exitX + (int)((random8(2) == 0 ? 1 : -1) * (sparkDist * 0.7f));
            int sy = exitY + (int)((random8(2) == 0 ? 1 : -1) * (sparkDist * 0.7f));
            if (sx >= 0 && sx < MATRIX_WIDTH && sy >= 0 && sy < MATRIX_HEIGHT) {
              leds[olb_xy(sx, sy)] = CRGB(200, 255, 255);
            }
          }
        }

        // 4. Der Ausgangspunkt selbst glüht intensiv als Gravitationszentrum
        uint8_t coreBrightness = (progress < 0.85f) ? 255 : (uint8_t)((1.0f - progress) * 255 / 0.15f);
        CRGB coreColor = CRGB(255, 255, 255);
        coreColor.nscale8_video(coreBrightness);
        leds[olb_xy(exitX, exitY)] = coreColor;

        FastLED.show();
      } else {
        generateDecorativeMaze();
        stateEnterTime = now;
        currentState = STATE_SCORE_DISPLAY;
      }
      break;
    }

    case STATE_GAME_OVER: {
      clearButtonPresses();
      unsigned long elapsed = now - stateEnterTime;
      const unsigned long BURN_DURATION = 1000UL;

      if (elapsed < BURN_DURATION) {
        FastLED.clear();

        // 1. Spielfeld als Basis ins leds[] rendern (ohne Spieler)
        renderGame(255, false);

        // Fortschritt: 0 (Start) bis 255 (Ende)
        uint8_t progress = (uint8_t)((elapsed * 255UL) / BURN_DURATION);

        // 2. Glutfarbe für die Wände berechnen
        CRGB wallFlameColor;
        if (progress < 40) {
          uint8_t heat = map(progress, 0, 39, 0, 255);
          wallFlameColor = blend(COLOR_WALL, CRGB(255, 230, 150), heat);
        } else if (progress < 120) {
          uint8_t heat = map(progress, 40, 119, 0, 255);
          wallFlameColor = blend(CRGB(255, 230, 150), CRGB(255, 60, 0), heat);
        } else if (progress < 200) {
          uint8_t heat = map(progress, 120, 199, 0, 255);
          wallFlameColor = blend(CRGB(255, 60, 0), CRGB(100, 0, 0), heat);
        } else {
          uint8_t heat = map(progress, 200, 254, 0, 255);
          wallFlameColor = blend(CRGB(100, 0, 0), CRGB::Black, heat);
        }

        // 3. Wände glühen lassen, Wege nach Schwarz faden
        for (int i = 0; i < NUM_LEDS; i++) {
          if (leds[i] == COLOR_WALL) {
            leds[i] = wallFlameColor; // Nur Wände glühen
          } else if (leds[i]) {
            leds[i].nscale8_video(255 - progress); // Wege/Rest faden dunkel
          }
        }

        FastLED.show();
      } else {
        generateDecorativeMaze();
        stateEnterTime = now;
        currentState = STATE_SCORE_DISPLAY;
      }
      break;
    }

    case STATE_SCORE_DISPLAY: {
      // 1. Hintergrund zeichnen: Labyrinth-Wände in COLOR_BG
      for (int y = 0; y < MATRIX_HEIGHT; y++) {
        for (int x = 0; x < MATRIX_WIDTH; x++) {
          leds[olb_xy(x, y)] = (grid[x][y] == CELL_WALL) ? COLOR_BG : CRGB::Black;
        }
      }

      // 2. Faden bis auf Schwarz (0) und zurück
      // 2. 1 Sekunde stehen lassen, danach abblenden bis auf Schwarz und wieder aufblenden
      unsigned long cycle = (now - stateEnterTime) % 2000UL; // 3-Sekunden-Zyklus
      uint8_t alpha = 255;
      if (cycle >= 1000UL) {
        alpha = (cos8((uint8_t)(((cycle - 1000UL) * 256UL) / 1000UL)) + 1) / 2;
      }

      char str[6];
      snprintf(str, sizeof(str), "%d", currentLevel);

      int len = strlen(str);
      int totalWidth = (len * 3) + (len - 1);
      int startOffset = (MATRIX_WIDTH - totalWidth) / 2;

      // 3. Level-Zahl mit Farbverlauf Gelb -> Blau rendern
      for (int i = 0; i < len; i++) {
        drawChar3x5Gradient(str[i], startOffset + (i * 4), 6, alpha);
      }

      FastLED.show();

      if ((now - stateEnterTime > 500) && anyButtonPressed()) {
        clearButtonPresses();
        if (levelElapsedMs < levelTotalDuration) {
          startLevel(currentLevel + 1);
        } else {
          generateDecorativeMaze();
          currentState = STATE_INTRO;
        }
      }
      break;
    }
  }

  if (!olb_waitMs(5)) return;
}

} // namespace game_MazeRace



// ============================================================================
// Nano_Hexagon - namespace game_Nano_Hexagon
// ============================================================================
namespace game_Nano_Hexagon {

// Treiber: "NodeMCU 1.0 (ESP-12E Module)"
// Name: Nano Hexagon
/*****************************************************
 * NANO HEXAGON
 * openLUXbox 16x16 Matrix
 *****************************************************/


/********************** DEFINES **********************/

static const auto MATRIX_W = 16;
static const auto MATRIX_H = 16;
static const auto NUM_LEDS = 256;
static const auto DATA_PIN = D4;
static const auto BRIGHTNESS = 51;

static const CRGB COLOR_PLAYER = CRGB::Green;
static const CRGB COLOR_BAR = CRGB::Red;
static const CRGB COLOR_SCORE = CRGB(0, 40, 0);

static const auto BTN_LEFT = D5;
static const auto BTN_RIGHT = D2;
static const auto BTN_DOWN = D1;
static const auto BTN_UP = D6;

static const auto DEBOUNCE_TIME = 30;

static const auto START_SPEED = 1.0;
static const auto SPEED_STEP = 0.5;
static const auto SPEED_INTERVAL = 5000;

static const auto BAR_MIN = 3;
static const auto BAR_MAX = 8;

static const auto BAR_DELAY = 2000;

static const auto EXPLOSION_TIME = 2000;
static const auto COLLAPSE_TIME = 1000;
static const auto COLLAPSE_STEPS = 8;

/*********************** STRUCTS *********************/

struct Button {
  int pin;
  bool stable, lastRaw;
  unsigned long lastChange;
};

struct Bar {
  int dir;
  int pos, offset, width;
  bool active;
  unsigned long startTime;
};

struct Particle {
  float x, y, vx, vy;
};

/******************** PROTOTYPEN *********************/

bool readButton(Button&);

void drawChar3x5(char c, int startX, int startY, uint8_t brightness, int gradMinY, int gradMaxY);
void drawTextNANO(uint8_t brightness);
void drawTextHEXAGON(uint8_t brightness);
void drawScoreScreen(int score, uint8_t brightness);
void showNanoHexagonIntro();
void playCollapseAnimation();

void startGame();
void playLoop();
void explodeLoop();
void scoreLoop();
void waitLoop();
void resetLoop();

void handleButtons();
void updateBars();
void drawGame();
bool checkCollision();
void startExplosion();

/******************** VARIABLEN **********************/

Button btns[4];
Bar bars[4];
Particle parts[10];

int playerX = 7, playerY = 7;

unsigned long gameStart, lastMove, lastSpeedUp, explodeStart;
float speed;

int partCount;
int collapseStep;
unsigned long lastCollapse;

enum State { PLAY, EXPLODE, SCORE, WAIT_INPUT, RESET };
State state;

/*********************** SETUP ***********************/

void setupGame() {
  FastLED.setBrightness(BRIGHTNESS);

  // 1 Sekunde Pause nach olb_init
  FastLED.clear();
  FastLED.show();
  if (!olb_waitMs(1000)) return;

  // 2. Nano Hexagon Intro
  showNanoHexagonIntro();
  if (olb_returnRequested()) return;

  // 3. Dunkelgrüne Schrumpf-Animation auch vor dem allerersten Spiel
  playCollapseAnimation();
  if (olb_returnRequested()) return;

  pinMode(BTN_LEFT, INPUT_PULLUP);
  pinMode(BTN_RIGHT, INPUT_PULLUP);
  pinMode(BTN_DOWN, INPUT_PULLUP);
  pinMode(BTN_UP, INPUT_PULLUP);

  btns[0] = {BTN_LEFT, HIGH, HIGH, 0};
  btns[1] = {BTN_RIGHT, HIGH, HIGH, 0};
  btns[2] = {BTN_DOWN, HIGH, HIGH, 0};
  btns[3] = {BTN_UP, HIGH, HIGH, 0};

  randomSeed(analogRead(A0) ^ ESP.getCycleCount());
  startGame();
}

/************************ LOOP ***********************/

void loopGame() {
  if (olb_checkReturn()) return;
  yield();
  if (state == PLAY) playLoop();
  if (state == EXPLODE) explodeLoop();
  if (state == SCORE) scoreLoop();
  if (state == WAIT_INPUT) waitLoop();
  if (state == RESET) resetLoop();
}

/******************* INTRO & SCORE SCHRIFT ***********/

// Zeichnet ein 3x5 Zeichen mit vertikalem Farbverlauf von COLOR_PLAYER nach COLOR_BAR
void drawChar3x5(char c, int startX, int startY, uint8_t brightness, int gradMinY, int gradMaxY) {
  uint8_t glyph[5] = {0, 0, 0, 0, 0};

  switch (c) {
    // Buchstaben
    case 'N': glyph[0] = 0b101; glyph[1] = 0b111; glyph[2] = 0b101; glyph[3] = 0b101; glyph[4] = 0b101; break;
    case 'A': glyph[0] = 0b010; glyph[1] = 0b101; glyph[2] = 0b111; glyph[3] = 0b101; glyph[4] = 0b101; break;
    case 'O': glyph[0] = 0b111; glyph[1] = 0b101; glyph[2] = 0b101; glyph[3] = 0b101; glyph[4] = 0b111; break;
    case 'H': glyph[0] = 0b101; glyph[1] = 0b101; glyph[2] = 0b111; glyph[3] = 0b101; glyph[4] = 0b101; break;
    case 'E': glyph[0] = 0b111; glyph[1] = 0b100; glyph[2] = 0b111; glyph[3] = 0b100; glyph[4] = 0b111; break;
    case 'X': glyph[0] = 0b101; glyph[1] = 0b101; glyph[2] = 0b010; glyph[3] = 0b101; glyph[4] = 0b101; break;
    case 'G': glyph[0] = 0b111; glyph[1] = 0b100; glyph[2] = 0b101; glyph[3] = 0b101; glyph[4] = 0b111; break;
    case 'S': glyph[0] = 0b111; glyph[1] = 0b100; glyph[2] = 0b111; glyph[3] = 0b001; glyph[4] = 0b111; break;
    case 'K': glyph[0] = 0b101; glyph[1] = 0b110; glyph[2] = 0b100; glyph[3] = 0b110; glyph[4] = 0b101; break;

    // Ziffern
    case '0': glyph[0] = 0b111; glyph[1] = 0b101; glyph[2] = 0b101; glyph[3] = 0b101; glyph[4] = 0b111; break;
    case '1': glyph[0] = 0b010; glyph[1] = 0b110; glyph[2] = 0b010; glyph[3] = 0b010; glyph[4] = 0b111; break;
    case '2': glyph[0] = 0b111; glyph[1] = 0b001; glyph[2] = 0b111; glyph[3] = 0b100; glyph[4] = 0b111; break;
    case '3': glyph[0] = 0b111; glyph[1] = 0b001; glyph[2] = 0b111; glyph[3] = 0b001; glyph[4] = 0b111; break;
    case '4': glyph[0] = 0b101; glyph[1] = 0b101; glyph[2] = 0b111; glyph[3] = 0b001; glyph[4] = 0b001; break;
    case '5': glyph[0] = 0b111; glyph[1] = 0b100; glyph[2] = 0b111; glyph[3] = 0b001; glyph[4] = 0b111; break;
    case '6': glyph[0] = 0b111; glyph[1] = 0b100; glyph[2] = 0b111; glyph[3] = 0b101; glyph[4] = 0b111; break;
    case '7': glyph[0] = 0b111; glyph[1] = 0b001; glyph[2] = 0b010; glyph[3] = 0b010; glyph[4] = 0b010; break;
    case '8': glyph[0] = 0b111; glyph[1] = 0b101; glyph[2] = 0b111; glyph[3] = 0b101; glyph[4] = 0b111; break;
    case '9': glyph[0] = 0b111; glyph[1] = 0b101; glyph[2] = 0b111; glyph[3] = 0b001; glyph[4] = 0b111; break;
  }

  for (int row = 0; row < 5; row++) {
    int curY = startY + row;
    if (curY < 0 || curY > 15) continue;

    // Vertikaler Farbverlauf von Grün nach Rot
    uint8_t blendAmount = map(curY, gradMinY, gradMaxY, 0, 255);
    CRGB pixelColor = blend(COLOR_PLAYER, COLOR_BAR, blendAmount);
    pixelColor.nscale8_video(brightness);

    for (int col = 0; col < 3; col++) {
      if (glyph[row] & (1 << (2 - col))) {
        int curX = startX + col;
        if (curX >= 0 && curX < 16) {
          leds[olb_xy(curX, curY)] = pixelColor;
        }
      }
    }
  }
}

void drawTextNANO(uint8_t brightness) {
  drawChar3x5('N', 0, 5, brightness, 5, 9);
  drawChar3x5('A', 4, 5, brightness, 5, 9);
  drawChar3x5('N', 8, 5, brightness, 5, 9);
  drawChar3x5('O', 12, 5, brightness, 5, 9);
}

void drawTextHEXAGON(uint8_t brightness) {
  drawChar3x5('H', 0, 2, brightness, 2, 13);
  drawChar3x5('E', 4, 2, brightness, 2, 13);
  drawChar3x5('X', 8, 2, brightness, 2, 13);
  drawChar3x5('A', 12, 2, brightness, 2, 13);

  drawChar3x5('G', 2, 9, brightness, 2, 13);
  drawChar3x5('O', 6, 9, brightness, 2, 13);
  drawChar3x5('N', 10, 9, brightness, 2, 13);
}

void drawScoreScreen(int score, uint8_t brightness) {
  char buf[8];
  sprintf(buf, "%d", score);
  int len = strlen(buf);

  // Zahl zentrieren in Zeile oben (Y=2..6)
  int startX = (16 - (len * 4 - 1)) / 2;
  if (startX < 0) startX = 0;

  for (int i = 0; i < len; i++) {
    drawChar3x5(buf[i], startX + (i * 4), 2, brightness, 2, 13);
  }

  // "SEK" zentriert in Zeile unten (Y=9..13)
  drawChar3x5('S', 2, 9, brightness, 2, 13);
  drawChar3x5('E', 6, 9, brightness, 2, 13);
  drawChar3x5('K', 10, 9, brightness, 2, 13);
}

void showNanoHexagonIntro() {
  for (int b = 0; b <= 255; b += 8) {
    FastLED.clear();
    drawTextNANO(b);
    FastLED.show();
    if (!olb_waitMs(20)) return;
  }
  if (!olb_waitMs(400)) return;
  for (int b = 255; b >= 0; b -= 8) {
    FastLED.clear();
    drawTextNANO(b);
    FastLED.show();
    if (!olb_waitMs(20)) return;
  }

  if (!olb_waitMs(250)) return;

  for (int b = 0; b <= 255; b += 8) {
    FastLED.clear();
    drawTextHEXAGON(b);
    FastLED.show();
    if (!olb_waitMs(20)) return;
  }
  if (!olb_waitMs(500)) return;
  for (int b = 255; b >= 0; b -= 8) {
    FastLED.clear();
    drawTextHEXAGON(b);
    FastLED.show();
    if (!olb_waitMs(20)) return;
  }

  if (!olb_waitMs(300)) return;
  FastLED.clear();
  FastLED.show();
}

// Führt die Schrumpf-Animation synchron aus (z.B. nach dem Intro)
void playCollapseAnimation() {
  for (int s = 0; s < COLLAPSE_STEPS; s++) {
    FastLED.clear();
    for (int y = s; y < 16 - s; y++) {
      for (int x = s; x < 16 - s; x++) {
        leds[olb_xy(x, y)] = COLOR_SCORE;
      }
    }
    FastLED.show();
    if (!olb_waitMs(COLLAPSE_TIME / COLLAPSE_STEPS)) return;
  }

  FastLED.clear();
  leds[olb_xy(7, 7)] = COLOR_PLAYER;
  FastLED.show();
  if (!olb_waitMs(300)) return;
}

/******************** GAME START *********************/

void startGame() {
  playerX = 7;
  playerY = 7;

  speed = START_SPEED;
  gameStart = millis();
  lastSpeedUp = millis();
  lastMove = millis();

  for (int i = 0; i < 4; i++) {
    bars[i].dir = i;
    bars[i].active = (i == 0);
    bars[i].pos = 0;
    bars[i].width = random(BAR_MIN, BAR_MAX + 1);
    bars[i].offset = random(0, 16 - bars[i].width);
    bars[i].startTime = gameStart + (i * BAR_DELAY);
  }

  state = PLAY;
}

/*********************** PLAY ************************/

void playLoop() {
  if (millis() - lastSpeedUp > SPEED_INTERVAL) {
    speed += SPEED_STEP;
    lastSpeedUp = millis();
  }

  handleButtons();
  updateBars();

  if (checkCollision()) {
    startExplosion();
    return;
  }

  drawGame();
}

/********************* BUTTONS ***********************/

bool readButton(Button &b) {
  bool raw = digitalRead(b.pin);

  if (raw != b.lastRaw) {
    b.lastChange = millis();
    b.lastRaw = raw;
  }

  if (millis() - b.lastChange > DEBOUNCE_TIME) {
    if (raw != b.stable) {
      b.stable = raw;
      if (b.stable == LOW) return true;
    }
  }
  return false;
}

void handleButtons() {
  if (readButton(btns[0]) && playerX > 0)  playerX--;
  if (readButton(btns[1]) && playerX < 15) playerX++;
  if (readButton(btns[2]) && playerY < 15) playerY++;
  if (readButton(btns[3]) && playerY > 0)  playerY--;
}

/*********************** BARS ************************/

void updateBars() {
  unsigned long interval = 1000 / speed;
  if (millis() - lastMove < interval) return;
  lastMove = millis();

  for (int i = 0; i < 4; i++) {
    if (!bars[i].active) {
      if (millis() > bars[i].startTime)
        bars[i].active = true;
      else
        continue;
    }

    bars[i].pos++;

    if (bars[i].pos > 15) {
      bars[i].pos = 0;
      bars[i].width = random(BAR_MIN, BAR_MAX + 1);
      bars[i].offset = random(0, 16 - bars[i].width);
    }
  }
}

/*********************** RENDER **********************/

void drawGame() {
  FastLED.clear();

  unsigned long now = millis();

  for (int i = 0; i < 4; i++) {
    if (!bars[i].active) continue;

    for (int w = 0; w < bars[i].width; w++) {
      int x, y;

      if (bars[i].dir == 0) { x = bars[i].offset + w; y = bars[i].pos; }
      if (bars[i].dir == 1) { x = bars[i].offset + w; y = 15 - bars[i].pos; }
      if (bars[i].dir == 2) { x = bars[i].pos; y = bars[i].offset + w; }
      if (bars[i].dir == 3) { x = 15 - bars[i].pos; y = bars[i].offset + w; }

      // Flammen-/Wabereffekt:
      // Moduliert Helligkeit & Rot/Orange-Nuance basierend auf Zeit und Pixel-Position
      uint8_t wave = sin8((now / 6) + (x * 25) + (y * 35));
      uint8_t redVal = map(wave, 0, 255, 90, 255);    // Dunkelrot bis sattes Hellrot
      uint8_t greenVal = map(wave, 0, 255, 0, 28);    // Leichtes Glühen bei Spitzen

      leds[olb_xy(x, y)] = CRGB(redVal, greenVal, 0);
    }
  }

  leds[olb_xy(playerX, playerY)] = COLOR_PLAYER;
  FastLED.show();
}

/********************* COLLISION *********************/

bool checkCollision() {
  for (int i = 0; i < 4; i++) {
    if (!bars[i].active) continue;

    for (int w = 0; w < bars[i].width; w++) {
      int bx, by;

      if (bars[i].dir == 0) { bx = bars[i].offset + w; by = bars[i].pos; }
      if (bars[i].dir == 1) { bx = bars[i].offset + w; by = 15 - bars[i].pos; }
      if (bars[i].dir == 2) { bx = bars[i].pos; by = bars[i].offset + w; }
      if (bars[i].dir == 3) { bx = 15 - bars[i].pos; by = bars[i].offset + w; }

      if (bx == playerX && by == playerY)
        return true;
    }
  }
  return false;
}

/********************* EXPLOSION *********************/

void startExplosion() {
  partCount = random(6, 8);

  for (int i = 0; i < partCount; i++) {
    parts[i].x = playerX;
    parts[i].y = playerY;
    parts[i].vx = random(-10, 10) / 10.0;
    parts[i].vy = random(-10, 10) / 10.0;
  }

  explodeStart = millis();
  state = EXPLODE;
}

void explodeLoop() {
  FastLED.clear();

  float fade = (millis() - explodeStart) * 255.0 / EXPLOSION_TIME;

  for (int i = 0; i < partCount; i++) {
    parts[i].x += parts[i].vx;
    parts[i].y += parts[i].vy;

    int x = parts[i].x;
    int y = parts[i].y;

    if (x < 0 || x > 15 || y < 0 || y > 15) continue;

    CRGB c = COLOR_PLAYER;
    c.fadeToBlackBy(fade);
    leds[olb_xy(x, y)] = c;
  }

  FastLED.show();

  if (millis() - explodeStart > EXPLOSION_TIME)
    state = SCORE;
}

/*********************** SCORE ***********************/

void scoreLoop() {
  // Kurze Pause nach der Explosion (500ms)
  FastLED.clear();
  FastLED.show();
  if (!olb_waitMs(300)) return;

  int score = (explodeStart - gameStart) / 1000;

  // Sanftes Einblenden der Score-Anzeige
  for (int b = 0; b <= 255; b += 15) {
    FastLED.clear();
    drawScoreScreen(score, b);
    FastLED.show();
    if (!olb_waitMs(20)) return;
  }

  // Display bleibt mit vollem Score stehen
  FastLED.clear();
  drawScoreScreen(score, 255);
  FastLED.show();

  // Taster-Zustände vor dem Warten synchronisieren (verhindert sofortiges Überspringen)
  for (int i = 0; i < 4; i++) {
    btns[i].lastRaw = digitalRead(btns[i].pin);
    btns[i].stable = btns[i].lastRaw;
    btns[i].lastChange = millis();
  }

  state = WAIT_INPUT;
}

/******************* WAIT FOR INPUT ******************/

void waitLoop() {
  for (int i = 0; i < 4; i++) {
    if (readButton(btns[i])) {
      collapseStep = 0;
      lastCollapse = millis();
      state = RESET;
    }
  }
}

/*********************** RESET ***********************/

void resetLoop() {
  if (millis() - lastCollapse < (COLLAPSE_TIME / COLLAPSE_STEPS))
    return;

  lastCollapse = millis();
  FastLED.clear();

  int s = collapseStep;

  for (int y = s; y < 16 - s; y++) {
    for (int x = s; x < 16 - s; x++) {
      leds[olb_xy(x, y)] = COLOR_SCORE;
    }
  }

  FastLED.show();
  collapseStep++;

  if (collapseStep >= COLLAPSE_STEPS) {
    FastLED.clear();
    leds[olb_xy(7, 7)] = COLOR_PLAYER;
    FastLED.show();
    if (!olb_waitMs(300)) return;

    startGame();
  }
}

} // namespace game_Nano_Hexagon


// ============================================================================
// Pump - namespace game_Pump
// ============================================================================
namespace game_Pump {

// Treiber: "NodeMCU 1.0 (ESP-12E Module)"
// Name: Pump!


// ===================== INCLUDES =====================

// ===================== DEFINES / KONSTANTEN =====================
static const auto LED_PIN = D4;
static const auto MATRIX_W = 16;
static const auto MATRIX_H = 16;
static const auto NUM_LEDS = 256;
static const auto BRIGHTNESS = 51;
static const auto FRAME_MS = 33;

static const auto BTN_LEFT_PIN = D5;
static const auto BTN_RIGHT_PIN = D2;
static const auto BTN_DOWN_PIN = D1;
static const auto BTN_UP_PIN = D6;
static const auto DEBOUNCE_MS = 30;

// Spielparameter
static const auto PRESSURE_MAX = 100.0f;
static const auto PRESSURE_START = 35.0f;
static const auto PUMP_GAIN = 3.0f;
static const auto LEAK_BASE = 6.0f;
static const auto LEAK_PER_LEVEL = 2.2f;
static const auto WRONG_PUMP_LOSS = 4.0f;
static const auto ACTIVE_SWITCH_MS = 4000UL;
static const auto SWITCH_GRACE_MS = 400UL;
static const auto TITLE_INFLATE_MS = 1500UL;
static const auto TITLE_BURST_MS = 650UL;
static const auto TITLE_SCROLL_MS = 3800UL;
static const auto BURST_MS = 1400;
static const auto LEVELUP_MS = 900;
static const auto GAMEOVER_LOCK_MS = 1000UL;

// Score
static const auto SCORE_BASE = 10;
static const auto SCORE_BONUS_MAX = 40;
static const auto SCORE_BONUS_PER_SEC = 2.0f;
static const auto SCORE_MAX = 9999;

// Pump-Druck-Anzeige (pro Button)
static const auto PUMP_METER_GAIN = 0.25f;
static const auto PUMP_METER_DECAY = 2.0f;
static const auto PUMP_BAR_MAX = 12;

// Ballon-Darstellung
static const auto BALLOON_R_MIN = 1.5f;
static const auto BALLOON_R_MAX = 6.5f;
static const auto START_PRESSURE = 40.0f;

// ===================== STRUCTS =====================
struct Button {
  uint8_t pin;
  bool stable;          // entprellter Zustand (true = gedrueckt)
  bool lastRaw;
  unsigned long lastChange;
  bool pressedEdge;     // Flanke HIGH->LOW im aktuellen Zyklus
};

struct Particle {
  float x, y, vx, vy;
  uint8_t hue;
  int16_t life;         // in Frames, <=0 inaktiv
};

enum GameState { ST_TITLE, ST_START, ST_PLAY, ST_BURST, ST_LEVELUP, ST_OVER };

// ===================== PROTOTYPEN =====================
void setPixel(int x, int y, CRGB c);
void updateButtons();
bool anyPressed();
void startGame();
void showLevelIntro(uint8_t lvl);
void startLevel(uint8_t lvl);
void updatePlay(unsigned long now, float dt);
void doPump(uint8_t btn);
void spawnBurst(uint8_t hueBase);
void updateParticles();
void drawParticles();
void drawBalloon(float pr);
void drawPumpMeters();
void drawNumber(uint16_t value, int yTop, uint8_t scale, CRGB c);
void drawStart(unsigned long now);
void drawOver(unsigned long now);
void drawTitle(unsigned long now);
bool playerActive(uint8_t player);
void chooseActivePair(bool switched);

// ===================== GLOBALE VARIABLEN =====================

Button buttons[4] = {
  {BTN_LEFT_PIN,  false, false, 0, false},
  {BTN_RIGHT_PIN, false, false, 0, false},
  {BTN_DOWN_PIN,  false, false, 0, false},
  {BTN_UP_PIN,    false, false, 0, false}
};

static const auto MAX_PARTICLES = 60;
Particle particles[MAX_PARTICLES];

// 3x5-Ziffern, pro Zeile 3 Bits (Bit 2 = linke Spalte)
const uint8_t DIGIT_FONT[10][5] = {
  {7, 5, 5, 5, 7},  // 0
  {2, 6, 2, 2, 7},  // 1
  {7, 1, 7, 4, 7},  // 2
  {7, 1, 7, 1, 7},  // 3
  {5, 5, 7, 1, 1},  // 4
  {7, 4, 7, 1, 7},  // 5
  {7, 4, 7, 5, 7},  // 6
  {7, 1, 1, 1, 1},  // 7
  {7, 5, 7, 5, 7},  // 8
  {7, 5, 7, 1, 7}   // 9
};

GameState state = ST_TITLE;
unsigned long stateStart = 0;
unsigned long lastFrame = 0;
unsigned long overScoreTime = 0;
bool overScoreShown = false;
bool overReady[4] = {false, false, false, false};

float pressure = PRESSURE_START;
uint8_t level = 1;
uint16_t score = 0;
float pumpMeter[4] = {0, 0, 0, 0};   // 0..1, Reihenfolge: links, rechts, unten, oben
uint8_t activePairIndex = 0;
uint8_t previousPairIndex = 0;
unsigned long lastActiveSwitch = 0;
unsigned long activeSwitchAt = 0;
bool switchGraceActive = false;
bool titleBurstSpawned = false;

// ===================== SETUP =====================
void setupGame() {
  FastLED.setBrightness(BRIGHTNESS);

  for (uint8_t i = 0; i < 4; i++) pinMode(buttons[i].pin, INPUT_PULLUP);
  for (uint8_t i = 0; i < 4; i++) {
    buttons[i].stable = false;
    buttons[i].lastRaw = false;
    buttons[i].lastChange = 0;
    buttons[i].pressedEdge = false;
  }

  FastLED.clear(true);

  randomSeed(analogRead(A0));   // A0 unbeschaltet
  for (uint8_t i = 0; i < MAX_PARTICLES; i++) particles[i].life = 0;

  pressure = PRESSURE_START;
  level = 1;
  score = 0;
  for (uint8_t i = 0; i < 4; i++) {
    pumpMeter[i] = 0.0f;
    overReady[i] = false;
  }
  activePairIndex = 0;
  previousPairIndex = 0;
  lastActiveSwitch = 0;
  activeSwitchAt = 0;
  switchGraceActive = false;
  titleBurstSpawned = false;
  overScoreShown = false;
  overScoreTime = 0;

  state = ST_TITLE;
  stateStart = millis();
  lastFrame = millis() - FRAME_MS;
  Serial.println(F("Pump! gestartet"));
}

// ===================== LOOP =====================
void loopGame() {
  if (olb_checkReturn()) return;
  yield();
  unsigned long now = millis();
  updateButtons();

  if (now - lastFrame < FRAME_MS) return;
  float dt = (now - lastFrame) / 1000.0f;
  if (dt > 0.1f) dt = 0.1f;
  lastFrame = now;

  FastLED.clear();

  switch (state) {
    case ST_TITLE:
      if (anyPressed()) {
        state = ST_START;
        stateStart = now;
        titleBurstSpawned = false;
      } else {
        drawTitle(now);
        if (now - stateStart >= TITLE_INFLATE_MS + TITLE_BURST_MS + TITLE_SCROLL_MS) {
          state = ST_START;
          stateStart = now;
        }
      }
      break;

    case ST_START:
      drawStart(now);
      if (anyPressed()) startGame();
      break;

    case ST_PLAY:
      updatePlay(now, dt);
      drawBalloon(pressure);
      drawPumpMeters();
      break;

    case ST_BURST:
      updateParticles();
      drawParticles();
      if (now - stateStart > BURST_MS) showLevelIntro(level + 1);
      break;

    case ST_LEVELUP:
      // Levelnummer vor jedem Level
      drawNumber(level, 3, 2, CRGB(255, 255, 0));
      if (now - stateStart > LEVELUP_MS) startLevel(level);
      break;

    case ST_OVER: {
      drawOver(now);
      // Ab diesem Frame ist der Score sichtbar; erst danach beginnt die Sperrzeit.
      if (!overScoreShown) {
        overScoreShown = true;
        overScoreTime = now;
        for (uint8_t i = 0; i < 4; i++) overReady[i] = false;
      }

      bool unlocked = now - overScoreTime >= GAMEOVER_LOCK_MS;
      bool freshPress = false;
      for (uint8_t i = 0; i < 4; i++) {
        if (!unlocked) {
          overReady[i] = false;
          buttons[i].pressedEdge = false;
        } else {
          // Erst eine vollstaendig entprellte Freigabe nach der Sperre schaltet scharf.
          if (!buttons[i].stable && !buttons[i].lastRaw &&
              now - buttons[i].lastChange >= DEBOUNCE_MS) overReady[i] = true;
          if (overReady[i] && buttons[i].pressedEdge) freshPress = true;
          buttons[i].pressedEdge = false;
        }
      }
      if (unlocked && freshPress) {
        // Diese Flanke fuehrt nur zum Startbildschirm, nicht direkt ins Spiel.
        state = ST_START;
        stateStart = now;
        for (uint8_t i = 0; i < 4; i++) overReady[i] = false;
      }
      break;
    }
  }

  FastLED.show();
}

// ===================== FUNKTIONEN =====================
void setPixel(int x, int y, CRGB c) {
  if (x < 0 || y < 0 || x >= MATRIX_W || y >= MATRIX_H) return;
  leds[olb_xy(x, y)] = c;
}

void updateButtons() {
  unsigned long now = millis();
  for (uint8_t i = 0; i < 4; i++) {
    Button &b = buttons[i];
    bool raw = (digitalRead(b.pin) == LOW);
    if (raw != b.lastRaw) {
      b.lastRaw = raw;
      b.lastChange = now;
    }
    if ((now - b.lastChange) >= DEBOUNCE_MS && raw != b.stable) {
      b.stable = raw;
      if (raw) b.pressedEdge = true;   // nur HIGH->LOW
    }
  }
}

// Liefert true, wenn seit der letzten Abfrage ein Button gedrueckt wurde.
// Setzt alle Flanken zurueck.
bool anyPressed() {
  bool any = false;
  for (uint8_t i = 0; i < 4; i++) {
    if (buttons[i].pressedEdge) any = true;
    buttons[i].pressedEdge = false;
  }
  return any;
}

void startGame() {
  Serial.println(F("Neues Spiel"));
  score = 0;
  showLevelIntro(1);
}

void showLevelIntro(uint8_t lvl) {
  level = lvl;
  state = ST_LEVELUP;
  stateStart = millis();
}

void startLevel(uint8_t lvl) {
  unsigned long now = millis();
  level = lvl;
  pressure = PRESSURE_START;
  chooseActivePair(false);
  switchGraceActive = false;
  for (uint8_t i = 0; i < MAX_PARTICLES; i++) particles[i].life = 0;
  for (uint8_t i = 0; i < 4; i++) {
    buttons[i].pressedEdge = false;
    pumpMeter[i] = 0;
  }
  state = ST_PLAY;
  stateStart = now;
  lastActiveSwitch = now;
  Serial.print(F("Level "));
  Serial.println(level);
}

bool playerActive(uint8_t player) {
  switch (activePairIndex) {
    case 0: return player < 2;
    case 1: return player == 0 || player == 2;
    case 2: return player == 0 || player == 3;
    case 3: return player == 1 || player == 2;
    case 4: return player == 1 || player == 3;
    default: return player >= 2;
  }
}

void chooseActivePair(bool switched) {
  previousPairIndex = activePairIndex;
  if (switched) {
    uint8_t choice = random(0, 5);
    activePairIndex = choice >= previousPairIndex ? choice + 1 : choice;
    activeSwitchAt = millis();
    switchGraceActive = true;
    for (uint8_t i = 0; i < 4; i++) pumpMeter[i] = 0;
  } else {
    activePairIndex = random(0, 6);
  }
}

void doPump(uint8_t btn) {
  if (playerActive(btn)) {
    pressure += PUMP_GAIN;
    pumpMeter[btn] += PUMP_METER_GAIN;
    if (pumpMeter[btn] > 1.0f) pumpMeter[btn] = 1.0f;
  } else {
    static const uint8_t pairs[6][2] = {
      {0, 1}, {0, 2}, {0, 3}, {1, 2}, {1, 3}, {2, 3}
    };
    bool justDeactivated = btn == pairs[previousPairIndex][0] || btn == pairs[previousPairIndex][1];
    if (!(switchGraceActive && justDeactivated && millis() - activeSwitchAt < SWITCH_GRACE_MS))
      pressure -= WRONG_PUMP_LOSS;
  }
}

void updatePlay(unsigned long now, float dt) {
  if (now - lastActiveSwitch >= ACTIVE_SWITCH_MS) {
    chooseActivePair(true);
    lastActiveSwitch = now;
  }
  if (switchGraceActive && now - activeSwitchAt >= SWITCH_GRACE_MS) switchGraceActive = false;

  for (uint8_t i = 0; i < 4; i++) {
    // Pump-Druck-Anzeige klingt ab
    pumpMeter[i] -= pumpMeter[i] * PUMP_METER_DECAY * dt;
    if (buttons[i].pressedEdge) {
      buttons[i].pressedEdge = false;
      doPump(i);
    }
  }

  // Luftverlust
  pressure -= (LEAK_BASE + LEAK_PER_LEVEL * (level - 1)) * dt;

  if (pressure >= PRESSURE_MAX) {
    pressure = PRESSURE_MAX;

    // Score: Grundpunkte + Zeitbonus (je schneller, desto mehr)
    float secs = (now - stateStart) / 1000.0f;
    int bonus = SCORE_BONUS_MAX - (int)(secs * SCORE_BONUS_PER_SEC);
    if (bonus < 0) bonus = 0;
    uint32_t s = (uint32_t)score + SCORE_BASE + bonus;
    if (s > SCORE_MAX) s = SCORE_MAX;
    score = (uint16_t)s;

    spawnBurst(random(0, 255));
    state = ST_BURST;
    stateStart = now;
    Serial.print(F("PLATZ! Score: "));
    Serial.println(score);
  } else if (pressure <= 0) {
    pressure = 0;
    state = ST_OVER;
    stateStart = now;
    overScoreShown = false;
    Serial.print(F("Game Over, Score: "));
    Serial.println(score);
  }
}

void spawnBurst(uint8_t hueBase) {
  for (uint8_t i = 0; i < MAX_PARTICLES; i++) {
    float a = random(0, 628) / 100.0f;
    float sp = random(5, 30) / 10.0f;
    particles[i].x = 7.5f;
    particles[i].y = 7.5f;
    particles[i].vx = cosf(a) * sp;
    particles[i].vy = sinf(a) * sp;
    particles[i].hue = hueBase + random(0, 60);
    particles[i].life = random(15, 40);
  }
}

void updateParticles() {
  for (uint8_t i = 0; i < MAX_PARTICLES; i++) {
    Particle &p = particles[i];
    if (p.life <= 0) continue;
    p.x += p.vx * 0.5f;
    p.y += p.vy * 0.5f;
    p.vy += 0.05f;
    p.life--;
  }
}

void drawParticles() {
  for (uint8_t i = 0; i < MAX_PARTICLES; i++) {
    Particle &p = particles[i];
    if (p.life <= 0) continue;
    uint8_t v = p.life > 20 ? 255 : p.life * 12;
    setPixel((int)(p.x + 0.5f), (int)(p.y + 0.5f), CHSV(p.hue, 255, v));
  }
}

void drawBalloon(float pr) {
  float frac = pr / PRESSURE_MAX;
  if (frac < 0) frac = 0;
  if (frac > 1) frac = 1;
  float radius = BALLOON_R_MIN + frac * (BALLOON_R_MAX - BALLOON_R_MIN);

  // Fester Mittelpunkt: der Ballon bleibt im Spiel ruhig und ohne Pulsieren.
  float cx = 7.5f, cy = 7.0f;

  // Farbe: Blau(160) -> Gruen(96) -> Gelb(64) -> Rot(0)
  uint8_t hue = (uint8_t)(160 - frac * 160);
  for (int y = 0; y < MATRIX_H; y++) {
    for (int x = 0; x < MATRIX_W; x++) {
      float dx = x - cx, dy = y - cy;
      float d = sqrtf(dx * dx + dy * dy);
      // Weicher Rand: Randpixel werden anteilig heller
      float edge = radius + 0.5f - d;
      if (edge <= 0) continue;
      if (edge > 1) edge = 1;
      float shade = 1.0f - (d / radius) * 0.55f;       // Rundungs-Shading
      if (shade < 0.3f) shade = 0.3f;
      // Glanzpunkt oben links
      float hx = x - (cx - radius * 0.35f), hy = y - (cy - radius * 0.35f);
      uint8_t sat = (sqrtf(hx * hx + hy * hy) < radius * 0.3f) ? 120 : 255;
      setPixel(x, y, CHSV(hue, sat, (uint8_t)(255 * shade * edge)));
    }
  }
}

void drawPumpMeters() {
  // Aktive Spieler bleiben mit zwei LEDs an der Kante sichtbar; der Balken
  // waechst symmetrisch von dort bis zur bisherigen Maximal-Laenge.
  // Farben wie die Buttons: links gelb, rechts gruen, unten weiss, oben blau
  const CRGB colors[4] = {
    CRGB(255, 255, 0), CRGB(0, 255, 0), CRGB(255, 255, 255), CRGB(0, 0, 255)
  };
  for (uint8_t i = 0; i < 4; i++) {
    if (!playerActive(i)) continue;
    int halfLen = 1 + (int)(pumpMeter[i] * (PUMP_BAR_MAX / 2 - 1) + 0.5f);
    int len = 2 * halfLen;
    if (len > PUMP_BAR_MAX) len = PUMP_BAR_MAX;
    int start = (MATRIX_W - len) / 2;
    for (int k = 0; k < len; k++) {
      int p = start + k;
      switch (i) {
        case 0: setPixel(0, p, colors[i]); break;
        case 1: setPixel(15, p, colors[i]); break;
        case 2: setPixel(p, 15, colors[i]); break;
        case 3: setPixel(p, 0, colors[i]); break;
      }
    }
  }
}

// Zeichnet eine Zahl horizontal zentriert. Passt sie mit dem
// gewuenschten Massstab nicht auf die Matrix, wird Massstab 1 benutzt.
void drawNumber(uint16_t value, int yTop, uint8_t scale, CRGB c) {
  uint8_t digits[5];
  uint8_t n = 0;
  do {
    digits[n++] = value % 10;
    value /= 10;
  } while (value > 0 && n < 5);

  int width = n * 3 * scale + (n - 1) * scale;
  if (width > MATRIX_W && scale > 1) {
    yTop += (5 * scale - 5) / 2;      // vertikal mittig halten
    scale = 1;
    width = n * 3 + (n - 1);
  }
  int x0 = (MATRIX_W - width) / 2;

  for (uint8_t i = 0; i < n; i++) {
    uint8_t dgt = digits[n - 1 - i];
    int dx0 = x0 + i * 4 * scale;
    for (uint8_t row = 0; row < 5; row++) {
      for (uint8_t col = 0; col < 3; col++) {
        if (!(DIGIT_FONT[dgt][row] & (4 >> col))) continue;
        for (uint8_t sy = 0; sy < scale; sy++)
          for (uint8_t sx = 0; sx < scale; sx++)
            setPixel(dx0 + col * scale + sx, yTop + row * scale + sy, c);
      }
    }
  }
}

// Schrift: 5x7, Grossbuchstabe P, Kleinbuchstaben u/m/p mit p-Unterlaenge, Ausrufezeichen.
const uint8_t TITLE_GLYPHS[5][8] = {
  {30, 17, 17, 30, 16, 16, 16, 0}, // P
  {0, 0, 17, 17, 17, 19, 13, 0},   // u
  {0, 0, 26, 21, 21, 21, 21, 0},   // m
  {0, 30, 17, 17, 30, 16, 16, 16}, // p mit Unterlaenge
  {4, 4, 4, 4, 4, 0, 4, 0}         // !
};

void drawTitle(unsigned long now) {
  unsigned long elapsed = now - stateStart;
  if (elapsed < TITLE_INFLATE_MS) {
    uint8_t stroke = elapsed / 375;
    const float pressureSteps[4] = {20.0f, 38.0f, 58.0f, 82.0f};
    drawBalloon(pressureSteps[stroke > 3 ? 3 : stroke]);
    return;
  }
  if (elapsed < TITLE_INFLATE_MS + TITLE_BURST_MS) {
    if (!titleBurstSpawned) {
      spawnBurst(random(0, 255));
      titleBurstSpawned = true;
    }
    updateParticles();
    drawParticles();
    return;
  }

  unsigned long scrollElapsed = elapsed - TITLE_INFLATE_MS - TITLE_BURST_MS;
  float progress = scrollElapsed / (float)TITLE_SCROLL_MS;
  if (progress > 1.0f) progress = 1.0f;
  const int textWidth = 29;
  int x0 = (int)(MATRIX_W - progress * (MATRIX_W + textWidth));
  int x = x0;
  for (uint8_t glyph = 0; glyph < 5; glyph++) {
    uint8_t height = glyph == 3 ? 8 : 7;
    for (uint8_t row = 0; row < height; row++) {
      for (uint8_t col = 0; col < 5; col++) {
        if (!(TITLE_GLYPHS[glyph][row] & (16 >> col))) continue;
        int px = x + col;
        int py = (MATRIX_H - height) / 2 + row;
        if (px >= 0 && px < MATRIX_W)
          setPixel(px, py, CHSV((uint8_t)(now / 12 + glyph * 38 + row * 5), 255, 255));
      }
    }
    x += glyph == 4 ? 2 : 6;
  }
}

void drawStart(unsigned long now) {
  // A single gently pulsating balloon; no button markers. Radius: 2.85..3.95 px.
  // sinf(now / 480) gives an approximately 3-second full cycle in milliseconds.
  float radius = 3.4f + 0.55f * sinf(now / 480.0f);
  float pr = (radius - BALLOON_R_MIN) * PRESSURE_MAX /
             (BALLOON_R_MAX - BALLOON_R_MIN);
  drawBalloon(pr);
}

void drawOver(unsigned long now) {
  // Oben: schlaffer Ballon, Rot pulsiert
  uint8_t v = 80 + (sinf(now / 250.0f) + 1.0f) * 60;
  for (int y = 0; y < 7; y++)
    for (int x = 0; x < MATRIX_W; x++) {
      float dx = x - 7.5f, dy = y - 3.0f;
      if (sqrtf(dx * dx + dy * dy) < 2.2f) setPixel(x, y, CRGB(v, 0, 0));
    }
  // Schnur
  setPixel(7, 6, CRGB(60, 60, 60));
  setPixel(8, 7, CRGB(60, 60, 60));

  // Trennlinie
  for (int x = 1; x < 15; x++) setPixel(x, 8, CRGB(v / 3, 0, 0));

  // Unten: Score
  drawNumber(score, 10, 1, CRGB(255, 255, 0));
}

} // namespace game_Pump


// ============================================================================
// Shining - namespace game_Shining
// ============================================================================
namespace game_Shining {

// =============================================================================
// Board: NodeMCU 1.0 (ESP-12E Module)
// Name: Shining
// =============================================================================


// =============================================================================
// 1. DEFINES & KONFIGURATION
// =============================================================================

// Display-Hardware
static const auto LED_PIN = D4;
static const auto MATRIX_WIDTH = 16;
static const auto MATRIX_HEIGHT = 16;
static const auto NUM_LEDS = (MATRIX_WIDTH * MATRIX_HEIGHT);
static const auto MASTER_BRIGHTNESS = 51;

// Button-Pins (Pull-Up, Active LOW)
static const auto BTN_PIN_LEFT = D5;
static const auto BTN_PIN_RIGHT = D2;
static const auto BTN_PIN_DOWN = D1;
static const auto BTN_PIN_UP = D6;

static const auto DEBOUNCE_MS = 30;
static const auto NUM_BUTTONS = 4;

// Richtungs- & Farb-Indizes
enum DirIndex {
  DIR_LEFT  = 0, // Gelb  - Schießt von links nach rechts (+X)
  DIR_RIGHT = 1, // Grün  - Schießt von rechts nach links (-X)
  DIR_UP    = 2, // Blau  - Schießt von oben nach unten (+Y)
  DIR_DOWN  = 3  // Weiß  - Schießt von unten nach oben (-Y)
};

// =============================================================================
// 2. SPIELPARAMETER (Anpassbare Variablen/Konstanten)
// =============================================================================

const uint16_t FPS                      = 30;
const uint16_t FRAME_DELAY_MS           = 1000 / FPS;

// Geschwindigkeiten (in Millisekunden pro Bewegungsschritt)
const uint32_t CANNON_MOVE_INTERVAL_MS  = 125;  // 8 Pixel/Sekunde (1000/8)
const uint32_t SHOT_MOVE_INTERVAL_MS    = 30;   // Geschoss-Geschwindigkeit
const uint32_t FREEZE_DURATION_MS       = 1000; // 1 Sekunde Einfrierzeit bei Treffer

// Cluster-Wachstum
const uint32_t CLUSTER_INIT_INTERVAL_MS = 1500; // Start: 1 Punkt pro 1,5 Sekunden
const uint32_t CLUSTER_SPEEDUP_TIME_MS  = 10000;// Alle 10 Sekunden...
const uint32_t CLUSTER_INTERVAL_DEC_MS  = 50;   // ...um 0,05 Sek (50ms) schneller
const uint32_t CLUSTER_MIN_INTERVAL_MS  = 150;  // Minimale Wachstumszeit

// Wabern (Helligkeits-Oszillation)
const float    WABER_MIN_PERCENT        = 0.02f; // 2%
const float    WABER_MAX_PERCENT        = 0.12f; // 12%
const float    WABER_SPEED              = 0.005f;

// Farben für die 4 Buttons / Richtungen
const CRGB COLOR_LEFT   = CRGB(255, 230, 0);   // Gelb
const CRGB COLOR_RIGHT  = CRGB(0, 255, 0);     // Grün
const CRGB COLOR_UP     = CRGB(0, 100, 255);   // Blau
const CRGB COLOR_DOWN   = CRGB(255, 255, 255); // Weiß

const CRGB BUTTON_COLORS[4] = { COLOR_LEFT, COLOR_RIGHT, COLOR_UP, COLOR_DOWN };

// 3x5 Pixel Font für den Schriftzug "SHINING" (S, H, I, N, G)
const uint8_t CHAR_S[5] = { 0b111, 0b100, 0b111, 0b001, 0b111 };
const uint8_t CHAR_H[5] = { 0b101, 0b101, 0b111, 0b101, 0b101 };
const uint8_t CHAR_I[5] = { 0b111, 0b010, 0b010, 0b010, 0b111 };
const uint8_t CHAR_N[5] = { 0b111, 0b101, 0b101, 0b101, 0b101 };
const uint8_t CHAR_G[5] = { 0b111, 0b100, 0b101, 0b101, 0b111 };

// =============================================================================
// 3. DATENTYPEN & ENUMS
// =============================================================================

enum GameState {
  STATE_TITLE,
  STATE_PLAYING,
  STATE_GAMEOVER
};

struct Button {
  uint8_t  pin;
  bool     lastState;
  bool     pressedEvent;
  uint32_t lastDebounceTime;
};

struct Cannon {
  int8_t   pos;        // Position auf der Kante (1 bis 14)
  int8_t   dir;        // +1 oder -1 (Bewegungsrichtung)
  uint32_t lastMoveTime;
  uint32_t frozenUntil;
};

struct Shot {
  bool     active;
  float    x;
  float    y;
  int8_t   dx;
  int8_t   dy;
  uint8_t  colorIdx;
  uint32_t lastMoveTime;
};

struct ClusterPoint {
  int8_t   x;
  int8_t   y;
  uint8_t  colorIdx;
};

// =============================================================================
// 4. FUNKTIONSPROTOTYPEN
// =============================================================================

void initHardware();
void resetGame();
void respawnCenterCluster();
void triggerGameOverExplosion();
void updateButtons();
bool anyButtonPressed();

void updateGame();
void updateCannons();
void updateShots();
void updateCluster();
bool addClusterPoint(int8_t reqColor = -1);

void renderGame();
void renderWabern();
void renderCluster();
void renderShots();
void renderCannons();
void renderTitleScreen();
void renderGameOverScreen();
CRGB getDiagonalGradient(uint8_t x, uint8_t y);
void drawDigit3x5(uint8_t digit, int8_t startX, int8_t startY);
void drawScore(uint16_t score);

// =============================================================================
// 5. GLOBALE VARIABLEN
// =============================================================================


Button buttons[NUM_BUTTONS] = {
  { BTN_PIN_LEFT,  HIGH, false, 0 },
  { BTN_PIN_RIGHT, HIGH, false, 0 },
  { BTN_PIN_UP,    HIGH, false, 0 },
  { BTN_PIN_DOWN,  HIGH, false, 0 }
};

Cannon cannons[4];
Shot   shots[4];

// Cluster-Speicher (Maximaler Innenbereich: 14 x 14 = 196)
static const auto MAX_CLUSTER_POINTS = 200;
ClusterPoint cluster[MAX_CLUSTER_POINTS];
uint16_t clusterCount = 0;

// Gitter für schnelle Cluster-Kollisionsabfrage: -1 = leer, 0..3 = Farbe
int8_t grid[MATRIX_WIDTH][MATRIX_HEIGHT];

GameState currentState = STATE_TITLE;
uint16_t  score = 0;

uint32_t gameStartTime        = 0;
uint32_t lastClusterAddTime   = 0;
uint32_t currentClusterRate   = CLUSTER_INIT_INTERVAL_MS;
uint32_t lastSpeedupTime      = 0;
uint32_t gameOverTimer        = 0;
int8_t   gameOverX            = 7;
int8_t   gameOverY            = 7;

// 3x5 Pixel Font für Zahlen 0-9
const uint8_t DIGITS_3x5[10][5] = {
  { 0b111, 0b101, 0b101, 0b101, 0b111 }, // 0
  { 0b010, 0b110, 0b010, 0b010, 0b111 }, // 1
  { 0b111, 0b001, 0b111, 0b100, 0b111 }, // 2
  { 0b111, 0b001, 0b111, 0b001, 0b111 }, // 3
  { 0b101, 0b101, 0b111, 0b001, 0b001 }, // 4
  { 0b111, 0b100, 0b111, 0b001, 0b111 }, // 5
  { 0b111, 0b100, 0b111, 0b101, 0b111 }, // 6
  { 0b111, 0b001, 0b010, 0b010, 0b010 }, // 7
  { 0b111, 0b101, 0b111, 0b101, 0b111 }, // 8
  { 0b111, 0b101, 0b111, 0b001, 0b111 }  // 9
};

// =============================================================================
// 6. SETUP & LOOP
// =============================================================================

void drawChar3x5(const uint8_t fontChar[5], int8_t startX, int8_t startY, CRGB col) {
  for (uint8_t r = 0; r < 5; r++) {
    uint8_t rowBits = fontChar[r];
    for (uint8_t c = 0; c < 3; c++) {
      if (rowBits & (1 << (2 - c))) {
        int8_t px = startX + c;
        int8_t py = startY + r;
        if (px >= 0 && px < MATRIX_WIDTH && py >= 0 && py < MATRIX_HEIGHT) {
          leds[olb_xy(px, py)] = col;
        }
      }
    }
  }
}

void setupGame() {
  initHardware();
  resetGame();
  gameOverTimer = 0;

  currentState = STATE_TITLE;
}

void loopGame() {
  if (olb_checkReturn()) return;
  uint32_t currentMillis = millis();
  static uint32_t lastFrameTime = 0;

  updateButtons();

  switch (currentState) {
    case STATE_TITLE:
      renderTitleScreen();
      if (anyButtonPressed()) {
        resetGame();
        currentState = STATE_PLAYING;
      }
      break;

    case STATE_PLAYING:
      updateGame();
      renderGame();
      break;

    case STATE_GAMEOVER:
      renderGameOverScreen();
      // Kurze Sperrzeit (500ms), damit man nicht versehentlich sofort wegdrückt
      if (currentMillis - gameOverTimer > 500 && anyButtonPressed()) {
        resetGame();
        currentState = STATE_PLAYING;
      }
      break;
  }

  // Framerate Begrenzung auf 30 FPS
  while (millis() - lastFrameTime < FRAME_DELAY_MS) {
    if (olb_checkReturn()) return;
    yield();
  }
  lastFrameTime = millis();
  FastLED.show();
}

// =============================================================================
// 7. HARDWARE & KOORDINATENMAPPING
// =============================================================================

void initHardware() {
  Serial.begin(115200);

  // Echter Zufall über unbeschalteten Analog-Pin
  randomSeed(analogRead(A0) ^ millis());

  for (uint8_t i = 0; i < NUM_BUTTONS; i++) {
    pinMode(buttons[i].pin, INPUT_PULLUP);
    buttons[i].lastState = digitalRead(buttons[i].pin);
    buttons[i].pressedEvent = false;
    buttons[i].lastDebounceTime = 0;
  }

  FastLED.setBrightness(MASTER_BRIGHTNESS);
  FastLED.clear(true);
}

void updateButtons() {
  uint32_t now = millis();
  for (uint8_t i = 0; i < NUM_BUTTONS; i++) {
    buttons[i].pressedEvent = false;
    bool reading = digitalRead(buttons[i].pin);
    if (reading != buttons[i].lastState) {
      if ((now - buttons[i].lastDebounceTime) > DEBOUNCE_MS) {
        if (reading == LOW) { // Flankenwechsel HIGH -> LOW
          buttons[i].pressedEvent = true;
        }
        buttons[i].lastState = reading;
        buttons[i].lastDebounceTime = now;
      }
    }
  }
}

bool anyButtonPressed() {
  for (uint8_t i = 0; i < NUM_BUTTONS; i++) {
    if (buttons[i].pressedEvent) return true;
  }
  return false;
}

// =============================================================================
// 8. SPIEL-LOGIK & RESET
// =============================================================================

void respawnCenterCluster() {
  // 1. Bildschirm aufblitzen lassen (Weißer Flash)
  for (uint16_t i = 0; i < NUM_LEDS; i++) {
    leds[i] = CRGB(255, 255, 255);
  }
  FastLED.show();
  if (!olb_waitMs(100)) return;

  // 2. 50 Extrapunkte
  score += 50;

  // 3. Tempo sofort um 3 Stufen steigern
  uint32_t speedupAmount = 3 * CLUSTER_INTERVAL_DEC_MS;
  if (currentClusterRate > (CLUSTER_MIN_INTERVAL_MS + speedupAmount)) {
    currentClusterRate -= speedupAmount;
  } else {
    currentClusterRate = CLUSTER_MIN_INTERVAL_MS;
  }

  // 4. Grid & Cluster säubern
  for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
    for (uint8_t y = 0; y < MATRIX_HEIGHT; y++) {
      grid[x][y] = -1;
    }
  }
  clusterCount = 0;

  // 5. 4 Startpunkte in der Mitte neu erzeugen
  uint8_t startColors[4] = { 0, 1, 2, 3 };
  for (int i = 3; i > 0; i--) {
    int j = random(i + 1);
    uint8_t temp = startColors[i];
    startColors[i] = startColors[j];
    startColors[j] = temp;
  }

  int8_t cx = 7 + random(2);
  int8_t cy = 7 + random(2);
  grid[cx][cy] = startColors[0];
  cluster[0] = { cx, cy, startColors[0] };
  clusterCount = 1;

  for (uint8_t i = 1; i < 4; i++) {
    addClusterPoint(startColors[i]);
  }

  lastClusterAddTime = millis();
}

// Spektakuläre Farbexplosion ausgehend vom Game-Over-Punkt am Rand
void triggerGameOverExplosion() {
  // 1. Innehalten & den verursachenden Randpunkt deutlich hervorheben (ca. 1,2 Sek.)
  for (uint8_t b = 0; b < 12; b++) {
    FastLED.clear();

    // Restliches Spielfeld gedimmt anzeigen, damit der Kontext erhalten bleibt
    renderCluster();
    renderCannons();
    for (uint16_t i = 0; i < NUM_LEDS; i++) {
      leds[i].nscale8(70); // Stark abdunkeln
    }

    // Bereich direkt um den Game-Over-Punkt hervorheben
    CRGB highlightCol = (b % 2 == 0) ? CRGB(255, 255, 255) : CRGB(255, 0, 0);
    CRGB haloCol      = (b % 2 == 0) ? CRGB(255, 0, 0)     : CRGB(80, 0, 0);

    for (int8_t dx = -1; dx <= 1; dx++) {
      for (int8_t dy = -1; dy <= 1; dy++) {
        int8_t nx = gameOverX + dx;
        int8_t ny = gameOverY + dy;
        if (nx >= 0 && nx < MATRIX_WIDTH && ny >= 0 && ny < MATRIX_HEIGHT) {
          if (dx == 0 && dy == 0) {
            leds[olb_xy(nx, ny)] = highlightCol;
          } else {
            leds[olb_xy(nx, ny)] = haloCol;
          }
        }
      }
    }

    FastLED.show();
    if (!olb_waitMs(100)) return;
  }

  // 2. Schockwelle expandiert vom Game-Over-Punkt aus über das gesamte Feld
  float maxRadius = 22.0f; // Reicht bis in die gegenüberliegende Ecke

  for (float r = 0.5f; r <= maxRadius; r += 0.9f) {
    FastLED.clear();
    for (int8_t x = 0; x < MATRIX_WIDTH; x++) {
      for (int8_t y = 0; y < MATRIX_HEIGHT; y++) {
        float dx = x - (float)gameOverX;
        float dy = y - (float)gameOverY;
        float dist = sqrt(dx * dx + dy * dy);
        float diff = fabs(dist - r);

        if (diff < 1.8f) {
          float intensity = 1.0f - (diff / 1.8f);
          float angle = atan2(dy, dx) + 3.14159f; // 0 .. 2*PI
          uint8_t colorIdx = (uint8_t)(angle / (3.14159f * 0.5f)) % 4;
          CRGB col = BUTTON_COLORS[colorIdx];

          leds[olb_xy(x, y)] = CRGB(col.r * intensity, col.g * intensity, col.b * intensity);
        }
      }
    }

    // Glitzernde Funken
    for (uint8_t s = 0; s < 5; s++) {
      uint8_t sx = random(MATRIX_WIDTH);
      uint8_t sy = random(MATRIX_HEIGHT);
      leds[olb_xy(sx, sy)] = BUTTON_COLORS[random(4)];
    }

    FastLED.show();
    if (!olb_waitMs(28)) return;
  }

  // 3. Sanftes Ausglimmen / Verglühen
  for (int fade = 0; fade < 12; fade++) {
    for (uint16_t i = 0; i < NUM_LEDS; i++) {
      leds[i].nscale8(180);
    }
    FastLED.show();
    if (!olb_waitMs(25)) return;
  }
  FastLED.clear(true);
}

void resetGame() {
  score = 0;
  clusterCount = 0;
  gameStartTime = millis();
  lastClusterAddTime = millis();
  lastSpeedupTime = millis();
  currentClusterRate = CLUSTER_INIT_INTERVAL_MS;

  // Grid leeren
  for (uint8_t x = 0; x < MATRIX_WIDTH; x++) {
    for (uint8_t y = 0; y < MATRIX_HEIGHT; y++) {
      grid[x][y] = -1;
    }
  }

  // Schüsse leeren
  for (uint8_t i = 0; i < 4; i++) {
    shots[i].active = false;
  }

  // Kanonen initialisieren (Position 1 bis 14)
  for (uint8_t i = 0; i < 4; i++) {
    cannons[i].pos = 2 + (i * 3); // Leicht versetzte Startpositionen
    cannons[i].dir = (i % 2 == 0) ? 1 : -1;
    cannons[i].lastMoveTime = millis();
    cannons[i].frozenUntil = 0;
  }

  // 4 Startpunkte in der Mitte erzeugen:
  uint8_t startColors[4] = { 0, 1, 2, 3 };
  for (int i = 3; i > 0; i--) {
    int j = random(i + 1);
    uint8_t temp = startColors[i];
    startColors[i] = startColors[j];
    startColors[j] = temp;
  }

  // Erster Punkt
  int8_t cx = 7 + random(2);
  int8_t cy = 7 + random(2);
  grid[cx][cy] = startColors[0];
  cluster[0] = { cx, cy, startColors[0] };
  clusterCount = 1;

  // Die restlichen 3 Punkte angrenzend hinzufügen
  for (uint8_t i = 1; i < 4; i++) {
    addClusterPoint(startColors[i]);
  }
}

void updateGame() {
  uint32_t now = millis();

  // 1. Schwierigkeitsgrad (Cluster-Geschwindigkeit) alle 10 Sek. steigern
  if (now - lastSpeedupTime >= CLUSTER_SPEEDUP_TIME_MS) {
    if (currentClusterRate > (CLUSTER_MIN_INTERVAL_MS + CLUSTER_INTERVAL_DEC_MS)) {
      currentClusterRate -= CLUSTER_INTERVAL_DEC_MS;
    } else {
      currentClusterRate = CLUSTER_MIN_INTERVAL_MS;
    }
    lastSpeedupTime = now;
  }

  // 2. Neuer Cluster-Punkt
  if (now - lastClusterAddTime >= currentClusterRate) {
    bool ok = addClusterPoint(-1); // Beliebige Farbe
    lastClusterAddTime = now;
    if (!ok) {
      // Rand erreicht -> Innehalten, hervorheben & Explosion
      triggerGameOverExplosion();
      if (olb_returnRequested()) return;
      currentState = STATE_GAMEOVER;
      gameOverTimer = millis();
      return;
    }
  }

  // 3. Kanonen bewegen & Buttons zum Schießen abfragen
  updateCannons();

  // 4. Schüsse bewegen & Kollision prüfen
  updateShots();
}

void updateCannons() {
  uint32_t now = millis();

  for (uint8_t i = 0; i < 4; i++) {
    // Schuss auslösen, falls Button gedrückt und kein Schuss aktiv
    if (buttons[i].pressedEvent && !shots[i].active) {
      shots[i].active = true;
      shots[i].colorIdx = i;
      shots[i].lastMoveTime = now;

      switch (i) {
        case DIR_LEFT:  // Von linker Kante nach rechts (+X)
          shots[i].x = 1;
          shots[i].y = cannons[i].pos;
          shots[i].dx = 1;
          shots[i].dy = 0;
          break;
        case DIR_RIGHT: // Von rechter Kante nach links (-X)
          shots[i].x = 14;
          shots[i].y = cannons[i].pos;
          shots[i].dx = -1;
          shots[i].dy = 0;
          break;
        case DIR_UP:    // Von oberer Kante nach unten (+Y)
          shots[i].x = cannons[i].pos;
          shots[i].y = 1;
          shots[i].dx = 0;
          shots[i].dy = 1;
          break;
        case DIR_DOWN:  // Von unterer Kante nach oben (-Y)
          shots[i].x = cannons[i].pos;
          shots[i].y = 14;
          shots[i].dx = 0;
          shots[i].dy = -1;
          break;
      }
    }

    // Bewegung der Kanone (wenn nicht eingefroren)
    if (now >= cannons[i].frozenUntil) {
      if (now - cannons[i].lastMoveTime >= CANNON_MOVE_INTERVAL_MS) {
        cannons[i].pos += cannons[i].dir;
        // Reflektieren an den Ecken (Bereich 1 bis 14)
        if (cannons[i].pos >= 14) {
          cannons[i].pos = 14;
          cannons[i].dir = -1;
        } else if (cannons[i].pos <= 1) {
          cannons[i].pos = 1;
          cannons[i].dir = 1;
        }
        cannons[i].lastMoveTime = now;
      }
    }
  }
}

void updateShots() {
  uint32_t now = millis();

  for (uint8_t i = 0; i < NUM_BUTTONS; i++) {
    if (!shots[i].active) continue;

    // Geschosse bewegen sich im festen Schritt-Intervall
    if (now - shots[i].lastMoveTime >= SHOT_MOVE_INTERVAL_MS) {
      shots[i].lastMoveTime = now;

      int8_t sx = (int8_t)shots[i].x;
      int8_t sy = (int8_t)shots[i].y;

      // 1. Kollisionsprüfung VOR der Bewegung (damit Pixel bei x=1/14 oder y=1/14 getroffen werden)
      if (sx >= 0 && sx < MATRIX_WIDTH && sy >= 0 && sy < MATRIX_HEIGHT) {
        if (grid[sx][sy] != -1) {
          if (grid[sx][sy] == shots[i].colorIdx) {
            grid[sx][sy] = -1; // Treffer! Punkt entfernen
            for (uint16_t c = 0; c < clusterCount; c++) {
              if (cluster[c].x == sx && cluster[c].y == sy) {
                cluster[c] = cluster[clusterCount - 1];
                clusterCount--;
                break;
              }
            }
            shots[i].active = false;
            score++;

            // Wurde der letzte Pixel weggeschossen?
            if (clusterCount == 0) {
              respawnCenterCluster();
              if (olb_returnRequested()) return;
            }
            continue; // Schuss verbraucht
          }
        }
      }

      // 2. Jetzt erst um 1 Pixel in Flugrichtung bewegen
      shots[i].x += shots[i].dx;
      shots[i].y += shots[i].dy;
      sx = (int8_t)shots[i].x;
      sy = (int8_t)shots[i].y;

      // 3. Treffer auf gegnerische Kanone an der Zielkante (friert Gegner ein)
      if (i == DIR_LEFT && sx >= 15) {
        if (cannons[DIR_RIGHT].pos == sy) {
          cannons[DIR_RIGHT].frozenUntil = now + FREEZE_DURATION_MS;
        }
        shots[i].active = false;
        continue;
      } else if (i == DIR_RIGHT && sx <= 0) {
        if (cannons[DIR_LEFT].pos == sy) {
          cannons[DIR_LEFT].frozenUntil = now + FREEZE_DURATION_MS;
        }
        shots[i].active = false;
        continue;
      } else if (i == DIR_UP && sy >= 15) {
        if (cannons[DIR_DOWN].pos == sx) {
          cannons[DIR_DOWN].frozenUntil = now + FREEZE_DURATION_MS;
        }
        shots[i].active = false;
        continue;
      } else if (i == DIR_DOWN && sy <= 0) {
        if (cannons[DIR_UP].pos == sx) {
          cannons[DIR_UP].frozenUntil = now + FREEZE_DURATION_MS;
        }
        shots[i].active = false;
        continue;
      }

      // 4. Spielfeld verlassen? -> Geschoss verpufft
      if (sx < 0 || sx >= MATRIX_WIDTH || sy < 0 || sy >= MATRIX_HEIGHT) {
        shots[i].active = false;
      }
    }
  }
}

// Fügt einen Punkt an einer freien, angrenzenden Position hinzu
bool addClusterPoint(int8_t reqColor) {
  if (clusterCount == 0) return false;

  // Freie Nachbarpositionen suchen
  struct Cand { int8_t x, y; };
  Cand candidates[MAX_CLUSTER_POINTS * 4];
  uint16_t candCount = 0;

  const int8_t dxs[4] = { 0, 0, -1, 1 };
  const int8_t dys[4] = { -1, 1, 0, 0 };

  for (uint16_t i = 0; i < clusterCount; i++) {
    for (uint8_t d = 0; d < 4; d++) {
      int8_t nx = cluster[i].x + dxs[d];
      int8_t ny = cluster[i].y + dys[d];

      // Liegt im Spielfeld?
      if (nx >= 0 && nx < MATRIX_WIDTH && ny >= 0 && ny < MATRIX_HEIGHT) {
        if (grid[nx][ny] == -1) {
          // Prüfen, ob bereits in Kandidatenliste
          bool alreadyIn = false;
          for (uint16_t k = 0; k < candCount; k++) {
            if (candidates[k].x == nx && candidates[k].y == ny) {
              alreadyIn = true;
              break;
            }
          }
          if (!alreadyIn) {
            candidates[candCount++] = { nx, ny };
          }
        }
      }
    }
  }

  if (candCount == 0) return false; // Kein Platz mehr

  // Zufälligen Kandidaten auswählen
  Cand chosen = candidates[random(candCount)];
  uint8_t cColor = (reqColor >= 0) ? reqColor : random(4);

  grid[chosen.x][chosen.y] = cColor;
  cluster[clusterCount++] = { chosen.x, chosen.y, cColor };

  // Game-Over-Bedingung: Wenn ein Punkt auf einer Außenlinie erscheint
  if (chosen.x == 0 || chosen.x == 15 || chosen.y == 0 || chosen.y == 15) {
    gameOverX = chosen.x;
    gameOverY = chosen.y;
    return false;
  }

  return true;
}

// =============================================================================
// 9. RENDERING & GRAFIK
// =============================================================================

void renderGame() {
  FastLED.clear();

  renderWabern();  // 1. Wabern (Halos um Punkte)
  renderCluster(); // 2. Feste Cluster-Punkte
  renderShots();   // 3. Geschosse
  renderCannons(); // 4. Kanonen am Rand
}

void renderWabern() {
  uint32_t now = millis();
  // Sinus-Oszillation zwischen WABER_MIN und WABER_MAX
  float wave = (sin(now * WABER_SPEED) + 1.0f) * 0.5f; // 0.0 .. 1.0
  float factor = WABER_MIN_PERCENT + wave * (WABER_MAX_PERCENT - WABER_MIN_PERCENT);

  const int8_t dxs[4] = { 0, 0, -1, 1 };
  const int8_t dys[4] = { -1, 1, 0, 0 };

  for (int8_t x = 1; x < 15; x++) {
    for (int8_t y = 1; y < 15; y++) {
      if (grid[x][y] != -1) continue; // Ist bereits Clusterpunkt

      uint16_t r = 0, g = 0, b = 0;
      uint8_t neighborCount = 0;

      for (uint8_t d = 0; d < 4; d++) {
        int8_t nx = x + dxs[d];
        int8_t ny = y + dys[d];
        if (nx >= 0 && nx < 16 && ny >= 0 && ny < 16) {
          int8_t c = grid[nx][ny];
          if (c != -1) {
            r += BUTTON_COLORS[c].r;
            g += BUTTON_COLORS[c].g;
            b += BUTTON_COLORS[c].b;
            neighborCount++;
          }
        }
      }

      if (neighborCount > 0) {
        // Mischfarbe berechnen
        CRGB mixed = CRGB(r / neighborCount, g / neighborCount, b / neighborCount);
        leds[olb_xy(x, y)] = CRGB(mixed.r * factor, mixed.g * factor, mixed.b * factor);
      }
    }
  }
}

void renderCluster() {
  for (uint16_t i = 0; i < clusterCount; i++) {
    int8_t x = cluster[i].x;
    int8_t y = cluster[i].y;
    leds[olb_xy(x, y)] = BUTTON_COLORS[cluster[i].colorIdx];
  }
}

void renderShots() {
  for (uint8_t i = 0; i < 4; i++) {
    if (shots[i].active) {
      int8_t sx = (int8_t)round(shots[i].x);
      int8_t sy = (int8_t)round(shots[i].y);
      if (sx >= 0 && sx < MATRIX_WIDTH && sy >= 0 && sy < MATRIX_HEIGHT) {
        leds[olb_xy(sx, sy)] = BUTTON_COLORS[shots[i].colorIdx];
      }
    }
  }
}

void renderCannons() {
  uint32_t now = millis();

  for (uint8_t i = 0; i < 4; i++) {
    int8_t cx = 0, cy = 0;
    switch (i) {
      case DIR_LEFT:  cx = 0;  cy = cannons[i].pos; break;
      case DIR_RIGHT: cx = 15; cy = cannons[i].pos; break;
      case DIR_UP:    cx = cannons[i].pos; cy = 0;  break;
      case DIR_DOWN:  cx = cannons[i].pos; cy = 15; break;
    }

    CRGB c = BUTTON_COLORS[i];

    // Wenn eingefroren: schnelles Blinken / gedimmtes Eisblau
    if (now < cannons[i].frozenUntil) {
      if ((now / 100) % 2 == 0) {
        c = CRGB(60, 180, 255); // Frost-Farbe
      } else {
        c = CRGB(10, 30, 60);
      }
    }

    leds[olb_xy(cx, cy)] = c;
  }
}

// =============================================================================
// 10. MENÜ- & GAMEOVER-BILDSCHIRME
// =============================================================================

void renderTitleScreen() {
  FastLED.clear();
  uint32_t now = millis();

  // 1. Aurora-Wabern im Hintergrund
  for (int8_t x = 0; x < MATRIX_WIDTH; x++) {
    for (int8_t y = 0; y < MATRIX_HEIGHT; y++) {
      float dx = x - 7.5f;
      float dy = y - 7.5f;
      float dist = sqrt(dx * dx + dy * dy);

      float wave = sin((dist * 0.8f) - (now * 0.005f));
      wave = (wave + 1.0f) * 0.5f;

      float brightness = wave * (1.0f - (dist / 12.0f));
      if (brightness < 0.0f) brightness = 0.0f;

      uint8_t colorProgress = (uint8_t)((dist * 18.0f) + (now * 0.04f)) % 255;
      CRGB baseColor;
      if (colorProgress < 64) {
        baseColor = blend(COLOR_LEFT, COLOR_RIGHT, colorProgress * 4);
      } else if (colorProgress < 128) {
        baseColor = blend(COLOR_RIGHT, COLOR_UP, (colorProgress - 64) * 4);
      } else if (colorProgress < 192) {
        baseColor = blend(COLOR_UP, COLOR_DOWN, (colorProgress - 128) * 4);
      } else {
        baseColor = blend(COLOR_DOWN, COLOR_LEFT, (colorProgress - 192) * 4);
      }

      // Hintergrund etwas sanfter/dunkler, damit die Schrift klar lesbar ist
      leds[olb_xy(x, y)] = CRGB(
        baseColor.r * (brightness * 0.22f),
        baseColor.g * (brightness * 0.22f),
        baseColor.b * (brightness * 0.22f)
      );
    }
  }

  // 2. Kristall-Kern in der Mitte (rotiert farblich)
  float coreBreath = (sin(now * 0.008f) + 1.0f) * 0.5f;
  float coreIntensity = 0.5f + (coreBreath * 0.5f);
  uint8_t shift = (now / 400) % 4;
  leds[olb_xy(7, 7)] = CRGB(BUTTON_COLORS[shift].r * coreIntensity,
                            BUTTON_COLORS[shift].g * coreIntensity,
                            BUTTON_COLORS[shift].b * coreIntensity);
  leds[olb_xy(8, 7)] = CRGB(BUTTON_COLORS[(shift + 1) % 4].r * coreIntensity,
                            BUTTON_COLORS[(shift + 1) % 4].g * coreIntensity,
                            BUTTON_COLORS[(shift + 1) % 4].b * coreIntensity);
  leds[olb_xy(8, 8)] = CRGB(BUTTON_COLORS[(shift + 2) % 4].r * coreIntensity,
                            BUTTON_COLORS[(shift + 2) % 4].g * coreIntensity,
                            BUTTON_COLORS[(shift + 2) % 4].b * coreIntensity);
  leds[olb_xy(7, 8)] = CRGB(BUTTON_COLORS[(shift + 3) % 4].r * coreIntensity,
                            BUTTON_COLORS[(shift + 3) % 4].g * coreIntensity,
                            BUTTON_COLORS[(shift + 3) % 4].b * coreIntensity);

  // 3. Scrollender Text "SHINING" mit 3s Start- & 3s Endpause
  // Phasen: 0..3000ms (Pause 1) | 3000..7000ms (Scroll 4s) | 7000..10000ms (Pause 2)
  const uint32_t SCROLL_PERIOD_MS = 10000;
  const uint32_t PAUSE_START_MS   = 3000;
  const uint32_t SCROLL_TIME_MS   = 4000;

  uint32_t cycleTime = now % SCROLL_PERIOD_MS;

  if (cycleTime >= PAUSE_START_MS && cycleTime < (PAUSE_START_MS + SCROLL_TIME_MS)) {
    uint32_t scrollProgress = cycleTime - PAUSE_START_MS;
    // Läuft in 4 Sekunden von ganz rechts (X=16) bis ganz links aus dem Bild (X=-32)
    int16_t startX = 16 - (int16_t)((scrollProgress * 48) / SCROLL_TIME_MS);
    int8_t textY = 5; // Zentriert auf 16 Pixel Höhe (5 bis 9)

    const uint8_t* word[7] = { CHAR_S, CHAR_H, CHAR_I, CHAR_N, CHAR_I, CHAR_N, CHAR_G };

    for (uint8_t i = 0; i < 7; i++) {
      int8_t letterX = startX + (i * 4); // 3 Pixel Zeichen + 1 Pixel Abstand
      drawChar3x5(word[i], letterX, textY, CRGB(255, 255, 255));
    }
  }

  // 4. "Shining"-Glitzern / Sparkles
  if (random8() < 60) {
    uint8_t sparkX = 1 + random8(14);
    uint8_t sparkY = 1 + random8(14);
    leds[olb_xy(sparkX, sparkY)] += CRGB(200, 200, 255);
  }
}

void renderGameOverScreen() {
  FastLED.clear();
  // Score anzeigen mit stufenlosem Diagonal-Farbverlauf
  drawScore(score);
}

// =============================================================================
// 11. SCORE RENDERING (Stufenloser diagonaler Farbverlauf von oben links nach unten rechts)
// =============================================================================

CRGB getDiagonalGradient(uint8_t x, uint8_t y) {
  // Diagonaler Wert von 0 (oben-links) bis 30 (unten-rechts)
  // Skaliert auf 0 .. 255 für flüssige Farbübergänge
  uint8_t pos = ((x + y) * 255) / 30;

  if (pos < 85) {
    // Phase 1: Gelb -> Grün
    uint8_t frac = (pos * 255) / 85;
    return blend(COLOR_LEFT, COLOR_RIGHT, frac);
  } else if (pos < 170) {
    // Phase 2: Grün -> Blau
    uint8_t frac = ((pos - 85) * 255) / 85;
    return blend(COLOR_RIGHT, COLOR_UP, frac);
  } else {
    // Phase 3: Blau -> Weiß
    uint8_t frac = ((pos - 170) * 255) / 85;
    return blend(COLOR_UP, COLOR_DOWN, frac);
  }
}

void drawDigit3x5(uint8_t digit, int8_t startX, int8_t startY) {
  if (digit > 9) return;
  for (uint8_t r = 0; r < 5; r++) {
    uint8_t rowBits = DIGITS_3x5[digit][r];
    for (uint8_t c = 0; c < 3; c++) {
      if (rowBits & (1 << (2 - c))) {
        int8_t px = startX + c;
        int8_t py = startY + r;
        if (px >= 0 && px < MATRIX_WIDTH && py >= 0 && py < MATRIX_HEIGHT) {
          leds[olb_xy(px, py)] = getDiagonalGradient(px, py);
        }
      }
    }
  }
}

void drawScore(uint16_t s) {
  // 1-stellige, 2-stellige oder 3-stellige Zentrierung
  if (s < 10) {
    // 1 Ziffer zentriert bei X=6, Y=5
    drawDigit3x5(s, 6, 5);
  } else if (s < 100) {
    // 2 Ziffern zentriert bei X=4 und X=8, Y=5
    drawDigit3x5(s / 10, 4, 5);
    drawDigit3x5(s % 10, 9, 5);
  } else {
    // 3 Ziffern bei X=2, X=6, X=10, Y=5 (bis 999)
    if (s > 999) s = 999;
    drawDigit3x5(s / 100, 2, 5);
    drawDigit3x5((s / 10) % 10, 6, 5);
    drawDigit3x5(s % 10, 10, 5);
  }
}

} // namespace game_Shining



// ============================================================================
// Snake - namespace game_Snake
// ============================================================================
namespace game_Snake {

// Name: Snake
/*
 * ============================================================================
 * Projekt: openLUXbox (oLb)
 * Spiel:   4-Player Co-op Snake (Party Edition)
 * Board:   NodeMCU 1.0 (ESP-12E Module)
 * ============================================================================
 */

// ============================================================================
// 1. INCLUDES
// ============================================================================

// ============================================================================
// 2. DEFINES & KONSTANTEN
// ============================================================================
// Hardware Pins
static const auto PIN_LED_DATA = D4;
static const auto PIN_BTN_LEFT = D5;
static const auto PIN_BTN_RIGHT = D2;
static const auto PIN_BTN_DOWN = D1;
static const auto PIN_BTN_UP = D6;

// Matrix Parameter
static const auto MATRIX_WIDTH = 16;
static const auto MATRIX_HEIGHT = 16;
static const auto NUM_LEDS = 256;
static const auto BRIGHTNESS = 50;

// Gameplay Parameter
static const auto INITIAL_SNAKE_LENGTH = 3;
static const auto MAX_SNAKE_LENGTH = 256;
static const auto INITIAL_SPEED_MS = 220;
static const auto MIN_SPEED_MS = 80;
static const auto SPEED_DECREMENT_MS = 3;
static const auto DEBOUNCE_DELAY_MS = 30;
static const auto GAMEOVER_DELAY_MS = 1200;

// ============================================================================
// 3. ENUMS & STRUCTS
// ============================================================================
enum GameState {
  STATE_TITLE,
  STATE_PLAYING,
  STATE_GAMEOVER,
  STATE_SCORE
};

enum Direction {
  DIR_NONE,
  DIR_UP,
  DIR_DOWN,
  DIR_LEFT,
  DIR_RIGHT
};

struct Point {
  int8_t x;
  int8_t y;
};

struct Button {
  uint8_t pin;
  uint8_t lastState;
  uint32_t lastDebounceTime;
};

// ============================================================================
// 4. FUNKTIONSPROTOTYPEN
// ============================================================================
void setPixel(int8_t x, int8_t y, CRGB color);
void handleInput();
void resetGame();
void spawnFood();
void updateGame();
void drawTitle();
void drawGame();
void drawGameOver();
void drawScore();
void drawDigit(uint8_t startX, uint8_t startY, uint8_t digit, CRGB color);

// ============================================================================
// 5. GLOBALE VARIABLEN
// ============================================================================

// Spielzustand
GameState currentState = STATE_TITLE;
uint32_t stateTimer = 0;

// Buttons
Button btnUp    = { PIN_BTN_UP,    HIGH, 0 };
Button btnDown  = { PIN_BTN_DOWN,  HIGH, 0 };
Button btnLeft  = { PIN_BTN_LEFT,  HIGH, 0 };
Button btnRight = { PIN_BTN_RIGHT, HIGH, 0 };

bool btnUpPressed    = false;
bool btnDownPressed  = false;
bool btnLeftPressed  = false;
bool btnRightPressed = false;

// Schlange & Futter
Point snake[MAX_SNAKE_LENGTH];
uint16_t snakeLength = INITIAL_SNAKE_LENGTH;
Direction currentDir = DIR_RIGHT;
Direction nextDir    = DIR_RIGHT;
Point food           = { 0, 0 };

// Gameplay-Timer & Score
uint32_t lastStepTime = 0;
uint16_t currentSpeedMs = INITIAL_SPEED_MS;
uint16_t score = 0;

// 3x5 Bitmap-Schriftart für Ziffern 0–9
const uint8_t FONT_3X5[10][5] = {
  { 0b111, 0b101, 0b101, 0b101, 0b111 }, // 0
  { 0b010, 0b110, 0b010, 0b010, 0b111 }, // 1
  { 0b111, 0b001, 0b111, 0b100, 0b111 }, // 2
  { 0b111, 0b001, 0b111, 0b001, 0b111 }, // 3
  { 0b101, 0b101, 0b111, 0b001, 0b001 }, // 4
  { 0b111, 0b100, 0b111, 0b001, 0b111 }, // 5
  { 0b111, 0b100, 0b111, 0b101, 0b111 }, // 6
  { 0b111, 0b001, 0b010, 0b010, 0b010 }, // 7
  { 0b111, 0b101, 0b111, 0b101, 0b111 }, // 8
  { 0b111, 0b101, 0b111, 0b001, 0b111 }  // 9
};

// ============================================================================
// 6. SETUP
// ============================================================================
void setupGame() {
  Serial.println(F("\n[openLUXbox] 4-Player Co-op Snake starting..."));

  pinMode(btnUp.pin, INPUT_PULLUP);
  pinMode(btnDown.pin, INPUT_PULLUP);
  pinMode(btnLeft.pin, INPUT_PULLUP);
  pinMode(btnRight.pin, INPUT_PULLUP);

  btnUp.lastState = HIGH; btnUp.lastDebounceTime = 0;
  btnDown.lastState = HIGH; btnDown.lastDebounceTime = 0;
  btnLeft.lastState = HIGH; btnLeft.lastDebounceTime = 0;
  btnRight.lastState = HIGH; btnRight.lastDebounceTime = 0;
  btnUpPressed = btnDownPressed = btnLeftPressed = btnRightPressed = false;

  FastLED.setBrightness(BRIGHTNESS);
  FastLED.clear();
  FastLED.show();

  randomSeed(analogRead(A0));

  resetGame();
  stateTimer = 0;
  currentState = STATE_TITLE;
}

// ============================================================================
// 7. LOOP
// ============================================================================
void loopGame() {
  if (olb_checkReturn()) return;
  handleInput();

  switch (currentState) {
    case STATE_TITLE:
      if (btnUpPressed || btnDownPressed || btnLeftPressed || btnRightPressed) {
        resetGame();
        currentState = STATE_PLAYING;
      }
      drawTitle();
      break;

    case STATE_PLAYING:
      updateGame();
      drawGame();
      break;

    case STATE_GAMEOVER:
      drawGameOver();
      if (millis() - stateTimer >= GAMEOVER_DELAY_MS) {
        currentState = STATE_SCORE;
      }
      break;

    case STATE_SCORE:
      if (btnUpPressed || btnDownPressed || btnLeftPressed || btnRightPressed) {
        currentState = STATE_TITLE;
      }
      drawScore();
      break;
  }

  FastLED.show();
}

// ============================================================================
// 8. HILFS- & HARDWARE-FUNKTIONEN
// ============================================================================

void setPixel(int8_t x, int8_t y, CRGB color) {
  if (x < 0 || x >= MATRIX_WIDTH || y < 0 || y >= MATRIX_HEIGHT) return;
  leds[olb_xy(x, y)] = color;
}

// Entprellte Tastenerkennung (Flanke HIGH -> LOW)
bool checkButton(Button &btn) {
  uint32_t now = millis();
  uint8_t reading = digitalRead(btn.pin);
  bool triggered = false;

  if (reading != btn.lastState) {
    if (reading == LOW && (now - btn.lastDebounceTime > DEBOUNCE_DELAY_MS)) {
      triggered = true;
      btn.lastDebounceTime = now;
    }
    btn.lastState = reading;
  }
  return triggered;
}

void handleInput() {
  btnUpPressed    = checkButton(btnUp);
  btnDownPressed  = checkButton(btnDown);
  btnLeftPressed  = checkButton(btnLeft);
  btnRightPressed = checkButton(btnRight);

  // Im Spiel: Richtungspufferung mit 180°-Sperre
  if (currentState == STATE_PLAYING) {
    if (btnUpPressed && currentDir != DIR_DOWN) {
      nextDir = DIR_UP;
    } else if (btnDownPressed && currentDir != DIR_UP) {
      nextDir = DIR_DOWN;
    } else if (btnLeftPressed && currentDir != DIR_RIGHT) {
      nextDir = DIR_LEFT;
    } else if (btnRightPressed && currentDir != DIR_LEFT) {
      nextDir = DIR_RIGHT;
    }
  }
}

// ============================================================================
// 9. SPIELLOGIK
// ============================================================================

void resetGame() {
  snakeLength = INITIAL_SNAKE_LENGTH;
  currentDir = DIR_RIGHT;
  nextDir = DIR_RIGHT;
  currentSpeedMs = INITIAL_SPEED_MS;
  score = 0;

  // Startposition Kopf: (8,8), Körper: (7,8), (6,8)
  snake[0] = { 8, 8 };
  snake[1] = { 7, 8 };
  snake[2] = { 6, 8 };

  spawnFood();
  lastStepTime = millis();
}

void spawnFood() {
  bool onSnake;
  do {
    onSnake = false;
    food.x = random(0, MATRIX_WIDTH);
    food.y = random(0, MATRIX_HEIGHT);

    for (uint16_t i = 0; i < snakeLength; i++) {
      if (snake[i].x == food.x && snake[i].y == food.y) {
        onSnake = true;
        break;
      }
    }
  } while (onSnake);
}

void updateGame() {
  uint32_t now = millis();
  if (now - lastStepTime < currentSpeedMs) {
    return;
  }
  lastStepTime = now;

  currentDir = nextDir;

  // Neuer Kopf anhand Richtung
  Point newHead = snake[0];
  switch (currentDir) {
    case DIR_UP:    newHead.y--; break;
    case DIR_DOWN:  newHead.y++; break;
    case DIR_LEFT:  newHead.x--; break;
    case DIR_RIGHT: newHead.x++; break;
    default: break;
  }

  // 1. Wand-Kollision
  if (newHead.x < 0 || newHead.x >= MATRIX_WIDTH || newHead.y < 0 || newHead.y >= MATRIX_HEIGHT) {
    currentState = STATE_GAMEOVER;
    stateTimer = millis();
    return;
  }

  // 2. Selbst-Kollision (gegen aktuellen Körper ohne Schwanzende)
  for (uint16_t i = 0; i < snakeLength - 1; i++) {
    if (snake[i].x == newHead.x && snake[i].y == newHead.y) {
      currentState = STATE_GAMEOVER;
      stateTimer = millis();
      return;
    }
  }

  // 3. Futter gefressen?
  bool ateFood = (newHead.x == food.x && newHead.y == food.y);

  if (ateFood) {
    score++;
    if (snakeLength < MAX_SNAKE_LENGTH) {
      snakeLength++;
    }
    // Geschwindigkeit steigern
    if (currentSpeedMs > MIN_SPEED_MS + SPEED_DECREMENT_MS) {
      currentSpeedMs -= SPEED_DECREMENT_MS;
    } else {
      currentSpeedMs = MIN_SPEED_MS;
    }
    spawnFood();
  }

  // Körper nachziehen
  for (int16_t i = snakeLength - 1; i > 0; i--) {
    snake[i] = snake[i - 1];
  }
  snake[0] = newHead;
}

// ============================================================================
// 10. RENDERING & GRAFIK
// ============================================================================

void drawTitle() {
  FastLED.clear();

  // Animiertes Snake-Icon ("S" in der Mitte)
  const Point logoS[] = {
    {8,4}, {7,4}, {6,4}, {5,5}, {5,6}, {6,7}, {7,7}, {8,8}, {9,9}, {9,10}, {8,11}, {7,11}, {6,11}
  };
  for (uint8_t i = 0; i < sizeof(logoS)/sizeof(logoS[0]); i++) {
    setPixel(logoS[i].x, logoS[i].y, CRGB::LimeGreen);
  }
  setPixel(8, 4, CRGB::White); // Kopf des Logo-S

  // Blinkende Richtungsanzeigen an den Kanten (Pulsieren / Takt)
  bool blinkState = (millis() / 350) % 2;
  if (blinkState) {
    // Oben: Blau (D6)
    setPixel(7, 0, CRGB::Blue);
    setPixel(8, 0, CRGB::Blue);

    // Unten: Weiß / Hellgrau (D1)
    setPixel(7, 15, CRGB(180, 180, 180));
    setPixel(8, 15, CRGB(180, 180, 180));

    // Links: Gelb (D5)
    setPixel(0, 7, CRGB::Yellow);
    setPixel(0, 8, CRGB::Yellow);

    // Rechts: Grün (D2)
    setPixel(15, 7, CRGB::Green);
    setPixel(15, 8, CRGB::Green);
  }
}

void drawGame() {
  FastLED.clear();

  // Futter (Apfel) - Leicht pulsierend
  uint8_t breath = beatsin8(120, 160, 255);
  setPixel(food.x, food.y, CRGB(breath, 0, 0));

  // Schlangenkörper (Grün)
  for (uint16_t i = 1; i < snakeLength; i++) {
    setPixel(snake[i].x, snake[i].y, CRGB::LimeGreen);
  }

  // Schlangenkopf (Weiß)
  setPixel(snake[0].x, snake[0].y, CRGB::White);
}

void drawGameOver() {
  // Rotes Blinken (2 Blitze)
  uint32_t elapsed = millis() - stateTimer;
  if ((elapsed < 300) || (elapsed >= 600 && elapsed < 900)) {
    fill_solid(leds, NUM_LEDS, CRGB(180, 0, 0));
  } else {
    FastLED.clear();
  }
}

void drawDigit(uint8_t startX, uint8_t startY, uint8_t digit, CRGB color) {
  if (digit > 9) return;
  for (uint8_t row = 0; row < 5; row++) {
    uint8_t bits = FONT_3X5[digit][row];
    for (uint8_t col = 0; col < 3; col++) {
      if (bits & (1 << (2 - col))) {
        setPixel(startX + col, startY + row, color);
      }
    }
  }
}

void drawScore() {
  FastLED.clear();

  uint16_t displayScore = score;
  if (displayScore > 99) displayScore = 99;

  uint8_t tens = displayScore / 10;
  uint8_t ones = displayScore % 10;

  // Score zentriert anzeigen: Zehner bei X=4, Y=5 | Einer bei X=9, Y=5
  drawDigit(4, 5, tens, CRGB::Cyan);
  drawDigit(9, 5, ones, CRGB::Cyan);
}

} // namespace game_Snake


// ============================================================================
// Spiele-Tabelle (offizielle Namen aus den // Name:-Kommentaren)
// ============================================================================
struct OlbGameDef {
  const char* name;
  void (*setupGame)();
  void (*loopGame)();
};

static const OlbGameDef OLB_GAMES[] = {
  { "4 Pong",       game_4Pong::setupGame,       game_4Pong::loopGame       },
  { "CanoLbalt",    game_CanoLbalt::setupGame,   game_CanoLbalt::loopGame   },
  { "Frog",         game_Frog::setupGame,        game_Frog::loopGame        },
  { "KREUZFEUER",   game_Kreuzfeuer::setupGame,  game_Kreuzfeuer::loopGame  },
  { "LEDris",       game_LEDris::setupGame,      game_LEDris::loopGame      },
  { "LUX",          game_Lux::setupGame,         game_Lux::loopGame         },
  { "MazeRace",     game_MazeRace::setupGame,    game_MazeRace::loopGame    },
  { "Nano Hexagon", game_Nano_Hexagon::setupGame, game_Nano_Hexagon::loopGame },
  { "Pump!",        game_Pump::setupGame,        game_Pump::loopGame        },
  { "Shining",      game_Shining::setupGame,     game_Shining::loopGame     },
  { "Snake",        game_Snake::setupGame,       game_Snake::loopGame       }
};

static const uint8_t OLB_GAME_COUNT = (uint8_t)(sizeof(OLB_GAMES) / sizeof(OLB_GAMES[0]));

// ============================================================================
// Menue: 5x7-Pixelschrift, Laufschrift, Punkte, Tastenauswertung
// ============================================================================
static const char OLB_FONT_CHARS[] = " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.!abcdefghijklmnopqrstuvwxyz";

// 5x8-Pixelschrift mit Gross- und Kleinbuchstaben (Zeilen 0..7, Bit 4 = links)
static const uint8_t OLB_FONT[][8] = {
  { 0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b00000 }, // space
  { 0b01110, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001, 0b00000 }, // A
  { 0b11110, 0b10001, 0b10001, 0b11110, 0b10001, 0b10001, 0b11110, 0b00000 }, // B
  { 0b01110, 0b10001, 0b10000, 0b10000, 0b10000, 0b10001, 0b01110, 0b00000 }, // C
  { 0b11110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b11110, 0b00000 }, // D
  { 0b11111, 0b10000, 0b10000, 0b11110, 0b10000, 0b10000, 0b11111, 0b00000 }, // E
  { 0b11111, 0b10000, 0b10000, 0b11110, 0b10000, 0b10000, 0b10000, 0b00000 }, // F
  { 0b01110, 0b10001, 0b10000, 0b10111, 0b10001, 0b10001, 0b01111, 0b00000 }, // G
  { 0b10001, 0b10001, 0b10001, 0b11111, 0b10001, 0b10001, 0b10001, 0b00000 }, // H
  { 0b11111, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b11111, 0b00000 }, // I
  { 0b00111, 0b00010, 0b00010, 0b00010, 0b00010, 0b10010, 0b01100, 0b00000 }, // J
  { 0b10001, 0b10010, 0b10100, 0b11000, 0b10100, 0b10010, 0b10001, 0b00000 }, // K
  { 0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b10000, 0b11111, 0b00000 }, // L
  { 0b10001, 0b11011, 0b10101, 0b10101, 0b10001, 0b10001, 0b10001, 0b00000 }, // M
  { 0b10001, 0b11001, 0b10101, 0b10011, 0b10001, 0b10001, 0b10001, 0b00000 }, // N
  { 0b01110, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110, 0b00000 }, // O
  { 0b11110, 0b10001, 0b10001, 0b11110, 0b10000, 0b10000, 0b10000, 0b00000 }, // P
  { 0b01110, 0b10001, 0b10001, 0b10001, 0b10101, 0b10010, 0b01101, 0b00000 }, // Q
  { 0b11110, 0b10001, 0b10001, 0b11110, 0b10100, 0b10010, 0b10001, 0b00000 }, // R
  { 0b01111, 0b10000, 0b10000, 0b01110, 0b00001, 0b00001, 0b11110, 0b00000 }, // S
  { 0b11111, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00000 }, // T
  { 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01110, 0b00000 }, // U
  { 0b10001, 0b10001, 0b10001, 0b10001, 0b10001, 0b01010, 0b00100, 0b00000 }, // V
  { 0b10001, 0b10001, 0b10001, 0b10101, 0b10101, 0b10101, 0b01010, 0b00000 }, // W
  { 0b10001, 0b10001, 0b01010, 0b00100, 0b01010, 0b10001, 0b10001, 0b00000 }, // X
  { 0b10001, 0b10001, 0b01010, 0b00100, 0b00100, 0b00100, 0b00100, 0b00000 }, // Y
  { 0b11111, 0b00001, 0b00010, 0b00100, 0b01000, 0b10000, 0b11111, 0b00000 }, // Z
  { 0b01110, 0b10001, 0b10011, 0b10101, 0b11001, 0b10001, 0b01110, 0b00000 }, // 0
  { 0b00100, 0b01100, 0b00100, 0b00100, 0b00100, 0b00100, 0b01110, 0b00000 }, // 1
  { 0b01110, 0b10001, 0b00001, 0b00010, 0b00100, 0b01000, 0b11111, 0b00000 }, // 2
  { 0b11110, 0b00001, 0b00001, 0b01110, 0b00001, 0b00001, 0b11110, 0b00000 }, // 3
  { 0b00010, 0b00110, 0b01010, 0b10010, 0b11111, 0b00010, 0b00010, 0b00000 }, // 4
  { 0b11111, 0b10000, 0b11110, 0b00001, 0b00001, 0b10001, 0b01110, 0b00000 }, // 5
  { 0b00110, 0b01000, 0b10000, 0b11110, 0b10001, 0b10001, 0b01110, 0b00000 }, // 6
  { 0b11111, 0b00001, 0b00010, 0b00100, 0b01000, 0b01000, 0b01000, 0b00000 }, // 7
  { 0b01110, 0b10001, 0b10001, 0b01110, 0b10001, 0b10001, 0b01110, 0b00000 }, // 8
  { 0b01110, 0b10001, 0b10001, 0b01111, 0b00001, 0b00010, 0b01100, 0b00000 }, // 9
  { 0b00000, 0b00000, 0b00000, 0b00000, 0b00000, 0b01100, 0b01100, 0b00000 }, // .
  { 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00000, 0b00100, 0b00000 }, // !
  { 0b00000, 0b00000, 0b01110, 0b00001, 0b01111, 0b10001, 0b01111, 0b00000 }, // a
  { 0b10000, 0b10000, 0b10110, 0b11001, 0b10001, 0b10001, 0b11110, 0b00000 }, // b
  { 0b00000, 0b00000, 0b01110, 0b10000, 0b10000, 0b10001, 0b01110, 0b00000 }, // c
  { 0b00001, 0b00001, 0b01101, 0b10011, 0b10001, 0b10001, 0b01111, 0b00000 }, // d
  { 0b00000, 0b00000, 0b01110, 0b10001, 0b11111, 0b10000, 0b01110, 0b00000 }, // e
  { 0b00110, 0b01001, 0b01000, 0b11100, 0b01000, 0b01000, 0b01000, 0b00000 }, // f
  { 0b00000, 0b00000, 0b01111, 0b10001, 0b10001, 0b01111, 0b00001, 0b01110 }, // g
  { 0b10000, 0b10000, 0b10110, 0b11001, 0b10001, 0b10001, 0b10001, 0b00000 }, // h
  { 0b00100, 0b00000, 0b01100, 0b00100, 0b00100, 0b00100, 0b01110, 0b00000 }, // i
  { 0b00010, 0b00000, 0b00110, 0b00010, 0b00010, 0b00010, 0b10010, 0b01100 }, // j
  { 0b10000, 0b10000, 0b10010, 0b10100, 0b11000, 0b10100, 0b10010, 0b00000 }, // k
  { 0b01100, 0b00100, 0b00100, 0b00100, 0b00100, 0b00100, 0b01110, 0b00000 }, // l
  { 0b00000, 0b00000, 0b11010, 0b10101, 0b10101, 0b10101, 0b10101, 0b00000 }, // m
  { 0b00000, 0b00000, 0b10110, 0b11001, 0b10001, 0b10001, 0b10001, 0b00000 }, // n
  { 0b00000, 0b00000, 0b01110, 0b10001, 0b10001, 0b10001, 0b01110, 0b00000 }, // o
  { 0b00000, 0b00000, 0b11110, 0b10001, 0b10001, 0b11110, 0b10000, 0b10000 }, // p
  { 0b00000, 0b00000, 0b01111, 0b10001, 0b10001, 0b01111, 0b00001, 0b00001 }, // q
  { 0b00000, 0b00000, 0b10110, 0b11001, 0b10000, 0b10000, 0b10000, 0b00000 }, // r
  { 0b00000, 0b00000, 0b01111, 0b10000, 0b01110, 0b00001, 0b11110, 0b00000 }, // s
  { 0b00100, 0b00100, 0b11111, 0b00100, 0b00100, 0b00101, 0b00010, 0b00000 }, // t
  { 0b00000, 0b00000, 0b10001, 0b10001, 0b10001, 0b10011, 0b01101, 0b00000 }, // u
  { 0b00000, 0b00000, 0b10001, 0b10001, 0b10001, 0b01010, 0b00100, 0b00000 }, // v
  { 0b00000, 0b00000, 0b10001, 0b10001, 0b10101, 0b10101, 0b01010, 0b00000 }, // w
  { 0b00000, 0b00000, 0b10001, 0b01010, 0b00100, 0b01010, 0b10001, 0b00000 }, // x
  { 0b00000, 0b00000, 0b10001, 0b10001, 0b10001, 0b01111, 0b00001, 0b01110 }, // y
  { 0b00000, 0b00000, 0b11111, 0b00010, 0b00100, 0b01000, 0b11111, 0b00000 }, // z
};

static uint8_t olb_fontIndex(char c) {
  const char* p = strchr(OLB_FONT_CHARS, c);
  if (p == NULL) return 0;
  return (uint8_t)(p - OLB_FONT_CHARS);
}

static uint8_t olb_textWidth(const char* text) {
  uint8_t n = (uint8_t)strlen(text);
  if (n == 0) return 0;
  return (uint8_t)(n * 6U - 1U);
}

static void olb_drawText(const char* text, int16_t xStart, int8_t yStart, CRGB color) {
  int16_t curX = xStart;
  for (const char* p = text; *p != '\0'; ++p) {
    uint8_t idx = olb_fontIndex(*p);
    for (uint8_t row = 0; row < 8; ++row) {
      uint8_t bits = OLB_FONT[idx][row];
      int16_t y = (int16_t)yStart + (int16_t)row;
      if (y < 0 || y >= OLB_MATRIX_H) continue;
      for (uint8_t col = 0; col < 5; ++col) {
        if (bits & (1U << (4U - col))) {
          int16_t x = curX + (int16_t)col;
          if (x >= 0 && x < OLB_MATRIX_W) {
            leds[olb_xy((uint8_t)x, (uint8_t)y)] = color;
          }
        }
      }
    }
    curX += 6;
  }
}

struct OlbMenuButton {
  bool raw;
  bool stable;
  uint32_t changedAt;
};

static OlbMenuButton olb_menuButtons[OLB_BTN_COUNT];
static bool olb_menuPressed[OLB_BTN_COUNT] = { false, false, false, false };

static const uint8_t  OLB_MENU_FRAME_MS     = 25;
static const uint32_t OLB_MENU_SCROLL_MS    = 45;   // ca. 22 Pixel/s
static const int16_t  OLB_MENU_START_X      = 16;
static const int16_t  OLB_MENU_TITLE_Y      = 4;  // 8 Zeilen inkl. Unterlaengen
static int16_t  olb_menuScrollX             = OLB_MENU_START_X;
static uint32_t olb_menuScrollAccum         = 0;
static uint32_t olb_menuScrollWaitUntil     = 0;
static uint32_t olb_menuLastFrameMs         = 0;
static bool     olb_menuLatchActive         = false;

static void olb_menuInitButtons() {
  uint32_t now = millis();
  for (uint8_t i = 0; i < OLB_BTN_COUNT; ++i) {
    bool reading = (digitalRead(OLB_BTN_PINS[i]) == LOW);
    olb_menuButtons[i].raw = reading;
    olb_menuButtons[i].stable = reading;
    olb_menuButtons[i].changedAt = now;
    olb_menuPressed[i] = false;
  }
}

static void olb_menuReadButtons() {
  uint32_t now = millis();
  for (uint8_t i = 0; i < OLB_BTN_COUNT; ++i) {
    olb_menuPressed[i] = false;
    bool reading = (digitalRead(OLB_BTN_PINS[i]) == LOW);
    if (reading != olb_menuButtons[i].raw) {
      olb_menuButtons[i].raw = reading;
      olb_menuButtons[i].changedAt = now;
    }
    if (reading != olb_menuButtons[i].stable &&
        (uint32_t)(now - olb_menuButtons[i].changedAt) >= OLB_DEBOUNCE_MS) {
      olb_menuButtons[i].stable = reading;
      if (reading) {
        olb_menuPressed[i] = true;
      }
    }
  }
}

static void olb_menuResetScroll(uint32_t now) {
  olb_menuScrollX = OLB_MENU_START_X;
  olb_menuScrollAccum = 0;
  olb_menuScrollWaitUntil = now + 120UL;
}

static void olb_menuDraw() {
  fill_solid(leds, OLB_NUM_LEDS, CRGB::Black);

  const char* title = OLB_GAMES[olb_selectedGame].name;
  olb_drawText(title, olb_menuScrollX, OLB_MENU_TITLE_Y, CRGB(220, 245, 255));

  uint8_t dotsStartX = (uint8_t)((OLB_MATRIX_W - OLB_GAME_COUNT) / 2U);
  for (uint8_t i = 0; i < OLB_GAME_COUNT; ++i) {
    CRGB dotColor = (i == olb_selectedGame)
        ? CRGB(255, 200, 0)
        : CRGB(0, 90, 180);
    leds[olb_xy((uint8_t)(dotsStartX + i), (uint8_t)(OLB_MATRIX_H - 1))] = dotColor;
  }
}

static void olb_enterMenu() {
  olb_appState = OLB_APP_MENU;
  FastLED.setBrightness(OLB_MENU_BRIGHTNESS);
  olb_menuInitButtons();
  uint32_t now = millis();
  olb_menuResetScroll(now);
  olb_menuLastFrameMs = now - OLB_MENU_FRAME_MS;
  olb_menuLatchActive = olb_returnRequested();
  olb_menuDraw();
  FastLED.show();
}

static void olb_startSelectedGame() {
  olb_appState = OLB_APP_GAME;
  olb_menuPressed[0] = olb_menuPressed[1] = olb_menuPressed[2] = olb_menuPressed[3] = false;
  OLB_GAMES[olb_selectedGame].setupGame();
  yield();
  if (olb_returnRequested()) {
    olb_enterMenu();
  }
}

static void olb_menuLoop() {
  uint32_t now = millis();
  if ((uint32_t)(now - olb_menuLastFrameMs) < OLB_MENU_FRAME_MS) return;

  uint32_t elapsed = (uint32_t)(now - olb_menuLastFrameMs);
  if (elapsed > 100UL) elapsed = 100UL;
  olb_menuLastFrameMs = now;

  olb_menuReadButtons();

  bool latch = olb_checkReturn();
  if (latch) {
    if (!olb_menuLatchActive) {
      olb_menuLatchActive = true;
      olb_selectedGame = 0;
      olb_menuResetScroll(now);
    }
  } else {
    olb_menuLatchActive = false;
  }

  if (!latch) {
    if (olb_menuPressed[0]) { // links
      olb_selectedGame = (olb_selectedGame == 0)
          ? (uint8_t)(OLB_GAME_COUNT - 1U)
          : (uint8_t)(olb_selectedGame - 1U);
      olb_menuResetScroll(now);
    } else if (olb_menuPressed[1]) { // rechts
      olb_selectedGame = (uint8_t)((olb_selectedGame + 1U) % OLB_GAME_COUNT);
      olb_menuResetScroll(now);
    }

    if (olb_menuPressed[2] || olb_menuPressed[3]) { // unten oder oben startet
      olb_startSelectedGame();
      return;
    }
  }

  // Laufschrift des gewaehlten Titels
  if ((int32_t)(now - olb_menuScrollWaitUntil) >= 0) {
    olb_menuScrollAccum += elapsed;
    while (olb_menuScrollAccum >= OLB_MENU_SCROLL_MS) {
      olb_menuScrollAccum -= OLB_MENU_SCROLL_MS;
      --olb_menuScrollX;
    }
    int16_t titleWidth = (int16_t)olb_textWidth(OLB_GAMES[olb_selectedGame].name);
    if (olb_menuScrollX < -(titleWidth + 6)) {
      olb_menuScrollX = OLB_MENU_START_X;
      olb_menuScrollAccum = 0;
      olb_menuScrollWaitUntil = now + 250UL;
    }
  }

  olb_menuDraw();
  FastLED.show();
}

// ============================================================================
// Globales setup() / loop()
// ============================================================================
void setup() {
  Serial.begin(115200);
  Serial.println(F("\n[openLUXbox] oLb_collection startet"));

  // WLAN deaktivieren (TSD)
  WiFi.mode(WIFI_OFF);
  WiFi.forceSleepBegin();
  delay(1);

  // Watchdog NICHT per ESP.wdtDisable() abschalten: Der ESP8266-Core weist
  // ausdruecklich darauf hin, dass ein gestoppter Software-Watchdog nach
  // wenigen Sekunden einen Hardware-Watchdog-Reset ausloest. Stattdessen
  // bleibt er aktiv und wird durch yield()/delay() in allen Warteschleifen
  // sowie durch den globalen loop() regelmaessig gefuettert.

  // Tasterpins konfigurieren
  for (uint8_t i = 0; i < OLB_BTN_COUNT; ++i) {
    pinMode(OLB_BTN_PINS[i], INPUT_PULLUP);
  }

  // Zufallsseed ueber unbeschalteten Analogpin A0
  randomSeed(analogRead(A0));

  // Genau ein FastLED-Controller und ein gemeinsamer Framebuffer
  FastLED.addLeds<WS2812B, D4, GRB>(leds, 256);
  FastLED.setBrightness(OLB_INIT_BRIGHTNESS);
  FastLED.clear();
  FastLED.show();

  // Startintro genau einmal beim Kaltstart; waehrenddessen keine Tastenreaktion
  olb_v1_playIntro(leds);

  // Fuer das Menue TSD-Helligkeit setzen; Intro wird nicht wiederholt
  olb_initReturnState();
  olb_enterMenu();
}

void loop() {
  ESP.wdtFeed();
  if (olb_appState == OLB_APP_MENU) {
    olb_menuLoop();
    yield();
  } else {
    OLB_GAMES[olb_selectedGame].loopGame();
    yield();
    if (olb_returnRequested()) {
      olb_enterMenu();
    }
  }
}
