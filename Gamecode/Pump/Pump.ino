// Treiber: "NodeMCU 1.0 (ESP-12E Module)"
// openLUXbox - Pump! (kooperatives Spiel, 1-4 Spieler)

// ===================== INCLUDES =====================
#include <FastLED.h>
#include <ESP8266WiFi.h>
#include "olb_init_v1.h"

// ===================== DEFINES / KONSTANTEN =====================
#define LED_PIN        D4
#define MATRIX_W       16
#define MATRIX_H       16
#define NUM_LEDS       256
#define BRIGHTNESS     51          // 20 %
#define FRAME_MS       33          // ~30 FPS

#define BTN_LEFT_PIN   D5
#define BTN_RIGHT_PIN  D2
#define BTN_DOWN_PIN   D1
#define BTN_UP_PIN     D6
#define DEBOUNCE_MS    30

// Spielparameter
#define PRESSURE_MAX       100.0f   // Ballon voll
#define PRESSURE_START     35.0f
#define PUMP_GAIN          3.0f     // Druck pro Pumpstoss
#define LEAK_BASE          6.0f     // Druckverlust/s in Level 1
#define LEAK_PER_LEVEL     2.2f     // zusaetzlicher Verlust/s pro Level
#define WRONG_PUMP_LOSS    4.0f     // Druckverlust pro falschem Pumpstoss
#define ACTIVE_SWITCH_MS   4000UL   // Wechsel der aktiven Spieler
#define SWITCH_GRACE_MS    400UL    // Reaktionszeit nach einem Spielerwechsel
#define TITLE_INFLATE_MS   1500UL
#define TITLE_BURST_MS     650UL
#define TITLE_SCROLL_MS    3800UL
#define BURST_MS           1400
#define LEVELUP_MS         900
#define GAMEOVER_LOCK_MS   1000UL   // Lock starts when the score is visible

// Score
#define SCORE_BASE           10     // Punkte pro geschafftem Level
#define SCORE_BONUS_MAX      40     // max. Zeitbonus pro Level
#define SCORE_BONUS_PER_SEC  2.0f   // Bonusverlust pro Sekunde
#define SCORE_MAX            9999   // groesster darstellbarer Score

// Pump-Druck-Anzeige (pro Button)
#define PUMP_METER_GAIN    0.25f    // Zuwachs pro Tastendruck
#define PUMP_METER_DECAY   2.0f     // Abklingrate pro Sekunde (voll bei ~8 Druecken/s)
#define PUMP_BAR_MAX       12       // max. Balkenlaenge in Pixeln

// Ballon-Darstellung
#define BALLOON_R_MIN      1.5f     // Radius bei Druck 0
#define BALLOON_R_MAX      6.5f     // Radius bei vollem Druck
#define START_PRESSURE     40.0f    // Ballongroesse auf dem Startbildschirm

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
uint16_t olb_xy(uint8_t x, uint8_t y);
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
CRGB leds[NUM_LEDS];

Button buttons[4] = {
  {BTN_LEFT_PIN,  false, false, 0, false},
  {BTN_RIGHT_PIN, false, false, 0, false},
  {BTN_DOWN_PIN,  false, false, 0, false},
  {BTN_UP_PIN,    false, false, 0, false}
};

#define MAX_PARTICLES 60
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
void setup() {
  Serial.begin(115200);
  WiFi.mode(WIFI_OFF);
  WiFi.forceSleepBegin();
  delay(1);

  for (uint8_t i = 0; i < 4; i++) pinMode(buttons[i].pin, INPUT_PULLUP);

  FastLED.addLeds<WS2812B, LED_PIN, GRB>(leds, NUM_LEDS);
  FastLED.setBrightness(BRIGHTNESS);

  //Startanimation
  olb_v1_playIntro(leds);

  FastLED.clear(true);

  randomSeed(analogRead(A0));   // A0 unbeschaltet
  for (uint8_t i = 0; i < MAX_PARTICLES; i++) particles[i].life = 0;

  state = ST_TITLE;
  stateStart = millis();
  titleBurstSpawned = false;
  Serial.println(F("Pump! gestartet"));
}

// ===================== LOOP =====================
void loop() {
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
uint16_t olb_xy(uint8_t x, uint8_t y) {
  if (y % 2 == 0) return y * 16 + (15 - x);
  return y * 16 + x;
}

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