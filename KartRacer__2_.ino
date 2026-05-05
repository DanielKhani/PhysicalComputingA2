/* 
    * KartRacer.ino - CSE 493F Sp'26 A2
    * Daniel Khani
    * 
    * Pseudo-3D kart racer for ESP32-S3 Feather + SSD1306 OLED.
    * Original concept and implementation by author.
    * Code structure assisted by Claude (Anthropic) — used iteratively
    * for code review, debugging, and rendering math.
    * 
    * Pseudo-3D road projection technique inspired by:
    *   https://codeincomplete.com/articles/javascript-racer/
    *
    * OLED display setup pattern adapted from:
    *   makeabilitylab/p5js BallBounce demo
    *   https://github.com/makeabilitylab/p5js
    */

#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <Adafruit_NeoPixel.h>
#include <Adafruit_Sensor.h>
#include <Adafruit_ADXL343.h>

// =============== Display ===============
#define SCREEN_WIDTH  128
#define SCREEN_HEIGHT 64
#define OLED_RESET    -1
#define OLED_ADDR     0x3D
Adafruit_SSD1306 display(SCREEN_WIDTH, SCREEN_HEIGHT, &Wire, OLED_RESET);

// =============== Inputs ===============
const int JOY_X_PIN   = A0;
const int JOY_Y_PIN   = A1;
const int JOY_BTN_PIN = 5;
const int BUZZER_PIN  = 10;
const int VIBRO_PIN   = 11;

const int ADC_CENTER   = 2048;
const int ADC_DEADZONE = 250;

Adafruit_ADXL343 accel = Adafruit_ADXL343(12345);

// =============== Vibration ===============
unsigned long vibroEndMs = 0;
uint8_t vibroIntensity = 0;

void vibrate(int durationMs, uint8_t intensity = 200) {
  unsigned long endTime = millis() + durationMs;
  if (endTime > vibroEndMs || intensity > vibroIntensity) {
    vibroEndMs = endTime;
    vibroIntensity = intensity;
    analogWrite(VIBRO_PIN, intensity);
  }
}

void updateVibro() {
  if (vibroEndMs != 0 && millis() >= vibroEndMs) {
    analogWrite(VIBRO_PIN, 0);
    vibroEndMs = 0;
    vibroIntensity = 0;
  }
}

// =============== NeoPixels ===============
const int NEOPIXEL_PIN   = 6;
const int NEOPIXEL_COUNT = 8;
Adafruit_NeoPixel strip(NEOPIXEL_COUNT, NEOPIXEL_PIN, NEO_GRB + NEO_KHZ800);

// =============== Base tuning ===============
const float BASE_MAX_SPEED  = 3.5f;
const float BASE_ACCEL      = 0.05f;
const float BASE_STEER      = 0.06f;
const float BRAKE_RATE      = 0.08f;
const float COAST_RATE      = 0.015f;
const float OFFROAD_DRAG    = 3.0f;
const int   CRASH_FRAMES    = 30;

const float BASE_DRIFT_BOOST_MULT   = 1.4f;
const int   BASE_DRIFT_BOOST_FRAMES = 30;
const int   BASE_DRIFT_MIN_CHARGE   = 30;
const int   BASE_DRIFT_MAX_CHARGE   = 90;

const int   ITEM_BOOST    = 1;
const int   ITEM_SHIELD   = 2;
const int   ITEM_SLOWMO   = 3;
const int   ITEM_BOOST_FRAMES = 25;

const float AI_BASE_SPEED   = 2.45f;

const int   TRACK_LENGTH    = 30000;
const int   SEGMENT_LENGTH  = 50;
const int   NUM_SEGMENTS    = TRACK_LENGTH / SEGMENT_LENGTH;
const int   DRAW_DISTANCE   = 30;
const int   ROAD_WIDTH      = 1500;
const int   HORIZON_Y       = 24;
const int   CAMERA_DEPTH    = 70;
const unsigned long FRAME_MS = 33;

// =============== Characters ===============
struct Character {
  const char* name;
  float maxSpeedMult;
  float accelMult;
  float steerMult;
  float driftChargeMult;
  float boostDurMult;
  int   spdBar;
  int   accBar;
  int   drfBar;
};

const Character CHARACTERS[3] = {
  { "Balanced", 1.00f, 1.00f, 1.00f, 1.00f, 1.00f, 3, 3, 3 },
  { "Speedy",   1.10f, 0.85f, 0.90f, 0.85f, 1.00f, 5, 2, 2 },
  { "Drifter",  0.95f, 1.00f, 1.05f, 1.50f, 1.30f, 2, 3, 5 },
};
const int NUM_CHARACTERS = 3;
int currentCharacter = 0;

float MAX_SPEED;
float ACCEL_RATE;
float STEER_RATE;
float DRIFT_CHARGE_GAIN;
int   DRIFT_BOOST_FRAMES;

// =============== Sprites ===============
// Sprite types per track determine draw style.
// Each track has a fixed set of sprites placed along Z with side offset.
enum SpriteType { SPRITE_NONE, SPRITE_TREE, SPRITE_PINE, SPRITE_CACTUS, SPRITE_ROCK, SPRITE_POLE };

struct Sprite {
  int   z;       // distance along track
  float side;    // -1 = far left of road, +1 = far right (off-road area)
  uint8_t type;
};

const int MAX_SPRITES = 40;
Sprite sprites[MAX_SPRITES];
int numSprites = 0;

// =============== Game state ===============
enum GameState { TRACK_SELECT, CHAR_SELECT, COUNTDOWN, PLAYING, FINISHED, CRASHED };
GameState state = TRACK_SELECT;

float playerX     = 0;
float playerSpeed = 0;
float playerZ     = 0;
unsigned long raceStartMs  = 0;
unsigned long raceFinishMs = 0;
int crashTimer = 0;

int8_t trackCurve[NUM_SEGMENTS];
int currentTrack = 0;
unsigned long bestTimeMs[3] = {0, 0, 0};
const char* trackNames[3] = {"Speedway", "Twisty", "Hairpin"};
int trackMenuSelection = 0;
int charMenuSelection  = 0;

bool  drifting     = false;
int   driftDir     = 0;
float driftCharge  = 0;
int   boostFrames  = 0;

int   heldItem        = 0;
int   itemBoostFrames = 0;
int   slowMoFrames    = 0;
bool  shieldActive    = false;

const int NUM_ITEMS = 8;
int itemPositions[NUM_ITEMS];
bool itemTaken[NUM_ITEMS];

float aiZ = 0;
float aiSpeed = 0;

int countdownNum = 3;
unsigned long countdownStartMs = 0;

bool playerWon = false;

// =============== Input helpers ===============
bool prevBtn = HIGH;
unsigned long lastBtnChangeMs = 0;
const unsigned long DEBOUNCE_MS = 25;

bool clickEdge() {
  bool now = digitalRead(JOY_BTN_PIN);
  bool clicked = false;
  if (now != prevBtn && (millis() - lastBtnChangeMs) > DEBOUNCE_MS) {
    lastBtnChangeMs = millis();
    if (now == LOW && prevBtn == HIGH) clicked = true;
    prevBtn = now;
  }
  return clicked;
}

float readJoyX() {
  int raw = analogRead(JOY_X_PIN);
  int diff = raw - ADC_CENTER;
  if (abs(diff) < ADC_DEADZONE) return 0;
  return constrain(diff / 2048.0f, -1.0f, 1.0f);
}

float readJoyY() {
  int raw = analogRead(JOY_Y_PIN);
  int diff = raw - ADC_CENTER;
  if (abs(diff) < ADC_DEADZONE) return 0;
  return constrain(diff / 2048.0f, -1.0f, 1.0f);
}

float readTiltX() {
  sensors_event_t event;
  accel.getEvent(&event);
  return event.acceleration.x;
}

// =============== Buzzer ===============
void playTone(int freq, int durationMs) {
  tone(BUZZER_PIN, freq, durationMs);
}

void updateEngineSound() {
  static unsigned long lastPutter = 0;
  if (playerSpeed < 0.05f) return;
  unsigned long interval = 200 - (int)((playerSpeed / MAX_SPEED) * 150);
  if (boostFrames > 0 || itemBoostFrames > 0) interval = 30;
  if (millis() - lastPutter > interval) {
    int freq = 80 + (int)((playerSpeed / MAX_SPEED) * 120);
    if (boostFrames > 0 || itemBoostFrames > 0) freq += 100;
    tone(BUZZER_PIN, freq, 20);
    lastPutter = millis();
  }
}

// =============== Character resolve ===============
void applyCharacter(int idx) {
  const Character& c = CHARACTERS[idx];
  MAX_SPEED          = BASE_MAX_SPEED * c.maxSpeedMult;
  ACCEL_RATE         = BASE_ACCEL     * c.accelMult;
  STEER_RATE         = BASE_STEER     * c.steerMult;
  DRIFT_CHARGE_GAIN  = c.driftChargeMult;
  DRIFT_BOOST_FRAMES = (int)(BASE_DRIFT_BOOST_FRAMES * c.boostDurMult);
}

// =============== Track + sprite generation ===============
void generateSprites(int trackId) {
  numSprites = 0;
  uint8_t leftType, rightType;
  switch (trackId) {
    case 0: leftType = SPRITE_POLE;   rightType = SPRITE_TREE;   break;  // Speedway
    case 1: leftType = SPRITE_CACTUS; rightType = SPRITE_ROCK;   break;  // Twisty
    case 2: leftType = SPRITE_PINE;   rightType = SPRITE_PINE;   break;  // Hairpin
    default: leftType = SPRITE_TREE;  rightType = SPRITE_TREE;   break;
  }

  // Place sprites along the track at regular intervals with random side variations
  int spacing = TRACK_LENGTH / (MAX_SPRITES / 2 + 2);
  for (int i = 0; i < MAX_SPRITES / 2; i++) {
    if (numSprites >= MAX_SPRITES) break;
    // Left side
    sprites[numSprites].z = 800 + i * spacing + random(-spacing/4, spacing/4);
    sprites[numSprites].side = -1.3f - (random(0, 100) / 200.0f);  // -1.3 to -1.8
    sprites[numSprites].type = leftType;
    numSprites++;
    if (numSprites >= MAX_SPRITES) break;
    // Right side, offset so they're not paired
    sprites[numSprites].z = 800 + i * spacing + spacing/2 + random(-spacing/4, spacing/4);
    sprites[numSprites].side = 1.3f + (random(0, 100) / 200.0f);   // 1.3 to 1.8
    sprites[numSprites].type = rightType;
    numSprites++;
  }
}

void generateTrack(int trackId) {
  int seed; int curveRange; int straightChance;
  switch (trackId) {
    case 0: seed = 42;  curveRange = 2; straightChance = 60; break;
    case 1: seed = 123; curveRange = 3; straightChance = 25; break;
    case 2: seed = 999; curveRange = 4; straightChance = 15; break;
    default: seed = 42; curveRange = 2; straightChance = 50;
  }
  randomSeed(seed);
  int i = 0;
  while (i < NUM_SEGMENTS) {
    int len = random(8, 25);
    int curve = random(-curveRange, curveRange + 1);
    if (random(100) < straightChance) curve = 0;
    for (int j = 0; j < len && i < NUM_SEGMENTS; j++, i++) {
      trackCurve[i] = curve;
    }
  }
  for (int k = 0; k < 10 && k < NUM_SEGMENTS; k++) trackCurve[k] = 0;
  for (int k = NUM_SEGMENTS - 15; k < NUM_SEGMENTS; k++) {
    if (k >= 0) trackCurve[k] = 0;
  }

  int startZ = TRACK_LENGTH / 10;
  int endZ   = (TRACK_LENGTH * 9) / 10;
  int spacing = (endZ - startZ) / NUM_ITEMS;
  for (int k = 0; k < NUM_ITEMS; k++) {
    itemPositions[k] = startZ + k * spacing;
    itemTaken[k] = false;
  }

  generateSprites(trackId);
}

// =============== NeoPixels ===============
void updatePixels() {
  switch (state) {
    case TRACK_SELECT:
    case CHAR_SELECT: {
      uint32_t c = strip.Color(0, 50, 100);
      for (int i = 0; i < NEOPIXEL_COUNT; i++) strip.setPixelColor(i, c);
      break;
    }
    case COUNTDOWN: {
      uint32_t c = (countdownNum == 1) ? strip.Color(0, 200, 0)
                                       : strip.Color(200, 60, 0);
      for (int i = 0; i < NEOPIXEL_COUNT; i++) strip.setPixelColor(i, c);
      break;
    }
    case PLAYING: {
      strip.clear();
      if (boostFrames > 0 || itemBoostFrames > 0) {
        uint8_t pulse = (millis() / 50) % 2 ? 255 : 100;
        for (int i = 0; i < NEOPIXEL_COUNT; i++)
          strip.setPixelColor(i, strip.Color(pulse, pulse, pulse));
        break;
      }
      if (drifting) {
        int litCount = map((int)driftCharge, 0, BASE_DRIFT_MAX_CHARGE, 0, NEOPIXEL_COUNT);
        for (int i = 0; i < litCount; i++) {
          uint32_t c;
          if (driftCharge < BASE_DRIFT_MIN_CHARGE)             c = strip.Color(0, 0, 200);
          else if (driftCharge < (BASE_DRIFT_MAX_CHARGE * 2)/3) c = strip.Color(220, 100, 0);
          else                                                   c = strip.Color(255, 0, 0);
          strip.setPixelColor(i, c);
        }
        break;
      }
      if (shieldActive) {
        uint32_t c = strip.Color(180, 130, 0);
        for (int i = 0; i < NEOPIXEL_COUNT; i++) strip.setPixelColor(i, c);
        break;
      }
      bool offRoad = (playerX < -1.0f || playerX > 1.0f);
      int filled = (int)((playerSpeed / MAX_SPEED) * NEOPIXEL_COUNT);
      uint32_t c = offRoad ? strip.Color(150, 0, 0) : strip.Color(0, 100, 0);
      for (int i = 0; i < filled; i++) strip.setPixelColor(i, c);
      break;
    }
    case CRASHED: {
      uint32_t c = strip.Color(200, 0, 0);
      for (int i = 0; i < NEOPIXEL_COUNT; i++) strip.setPixelColor(i, c);
      break;
    }
    case FINISHED: {
      unsigned long t = millis();
      for (int i = 0; i < NEOPIXEL_COUNT; i++) {
        uint16_t hue = (uint16_t)(t * 8 + i * 8000);
        strip.setPixelColor(i, strip.gamma32(strip.ColorHSV(hue, 255, 200)));
      }
      break;
    }
  }
  strip.show();
}

// =============== Game logic ===============
void resetRace() {
  playerX = 0; playerSpeed = 0; playerZ = 0; crashTimer = 0;
  drifting = false; driftDir = 0; driftCharge = 0; boostFrames = 0;
  heldItem = 0; itemBoostFrames = 0; slowMoFrames = 0; shieldActive = false;
  for (int k = 0; k < NUM_ITEMS; k++) itemTaken[k] = false;
  aiZ = 0; aiSpeed = 0;
  playerWon = false;
}

void startCountdown() {
  applyCharacter(currentCharacter);
  resetRace();
  state = COUNTDOWN;
  countdownNum = 3;
  countdownStartMs = millis();
  playTone(440, 150);
}

void updateCountdown() {
  unsigned long elapsed = millis() - countdownStartMs;
  int n = 3 - (int)(elapsed / 800);
  if (n != countdownNum) {
    countdownNum = n;
    if (countdownNum >= 1) {
      playTone(440, 150);
    } else {
      playTone(880, 400);
      state = PLAYING;
      raceStartMs = millis();
    }
  }
}

void updateDrift(float steerInput, float jx) {
  bool turning = abs(steerInput) > 0.3f;
  bool counterSteering = (steerInput > 0 && jx < -0.4f) || (steerInput < 0 && jx > 0.4f);
  bool fastEnough = playerSpeed > MAX_SPEED * 0.5f;

  if (!drifting) {
    if (turning && counterSteering && fastEnough) {
      drifting = true;
      driftDir = (steerInput > 0) ? 1 : -1;
      driftCharge = 0;
    }
  } else {
    bool stillDrifting = turning && counterSteering && (playerSpeed > MAX_SPEED * 0.3f);
    if (stillDrifting) {
      driftCharge += DRIFT_CHARGE_GAIN;
      if (driftCharge > BASE_DRIFT_MAX_CHARGE) driftCharge = BASE_DRIFT_MAX_CHARGE;
    } else {
      if (driftCharge >= BASE_DRIFT_MIN_CHARGE) {
        boostFrames = DRIFT_BOOST_FRAMES;
        playTone(900, 150);
        vibrate(150, 180);   // drift boost release thump
      }
      drifting = false;
      driftCharge = 0;
      driftDir = 0;
    }
  }
}

void checkItemPickup() {
  for (int k = 0; k < NUM_ITEMS; k++) {
    if (itemTaken[k]) continue;
    if (playerZ >= itemPositions[k] && playerZ < itemPositions[k] + 100
        && abs(playerX) < 0.9f) {
      itemTaken[k] = true;
      int r = random(0, 10);
      if      (r < 5) heldItem = ITEM_BOOST;
      else if (r < 8) heldItem = ITEM_SHIELD;
      else            heldItem = ITEM_SLOWMO;
      playTone(1200, 80);
      vibrate(60, 120);    // item pickup chirp
    }
  }
}

void useItem() {
  if (heldItem == 0) return;
  switch (heldItem) {
    case ITEM_BOOST:
      itemBoostFrames = ITEM_BOOST_FRAMES;
      playTone(1400, 100);
      vibrate(200, 200);   // boost activation slam
      break;
    case ITEM_SHIELD:
      shieldActive = true;
      playTone(700, 150);
      break;
    case ITEM_SLOWMO:
      slowMoFrames = 90;
      playTone(300, 200);
      break;
  }
  heldItem = 0;
}

void updateAI() {
  int aiSeg = ((int)aiZ / SEGMENT_LENGTH) % NUM_SEGMENTS;
  if (aiSeg < 0) aiSeg += NUM_SEGMENTS;
  int curve = abs(trackCurve[aiSeg]);

  float targetSpeed = AI_BASE_SPEED;
  if (curve >= 3) targetSpeed *= 0.85f;
  if (curve >= 4) targetSpeed *= 0.85f;

  if (aiSpeed < targetSpeed) aiSpeed += 0.04f;
  if (aiSpeed > targetSpeed) aiSpeed -= 0.04f;

  aiZ += aiSpeed * 8;
}

void updatePlaying() {
  static bool slowMoSkip = false;
  if (slowMoFrames > 0) {
    slowMoFrames--;
    slowMoSkip = !slowMoSkip;
    if (slowMoSkip) return;
  }

  float jy = readJoyY();
  float jx = readJoyX();
  float tx = -readTiltX();

  if (clickEdge() && heldItem != 0) useItem();

  float steerInput = 0;
  const float TILT_DEADZONE = 0.8f;
  const float TILT_FULL     = 3.5f;
  if (tx > TILT_DEADZONE) {
    steerInput = (tx - TILT_DEADZONE) / (TILT_FULL - TILT_DEADZONE);
  } else if (tx < -TILT_DEADZONE) {
    steerInput = (tx + TILT_DEADZONE) / (TILT_FULL - TILT_DEADZONE);
  }
  steerInput = constrain(steerInput, -1.0f, 1.0f);

  updateDrift(steerInput, jx);

  bool gas   = jy < -0.2f;
  bool brake = jy > 0.2f;

  if (gas)        playerSpeed += ACCEL_RATE;
  else if (brake) playerSpeed -= BRAKE_RATE;
  else            playerSpeed -= COAST_RATE;

  bool offRoad = (playerX < -1.0f || playerX > 1.0f);
  if (offRoad) {
    playerSpeed -= COAST_RATE * OFFROAD_DRAG;
    vibrate(40, 70);
  }

  float effectiveMax = MAX_SPEED;
  if (boostFrames > 0)     { effectiveMax = MAX_SPEED * BASE_DRIFT_BOOST_MULT; boostFrames--; }
  if (itemBoostFrames > 0) { effectiveMax = MAX_SPEED * 1.6f;                  itemBoostFrames--; }

  if (playerSpeed < 0) playerSpeed = 0;
  if (playerSpeed > effectiveMax) playerSpeed = effectiveMax;

  float steerAmt = steerInput * STEER_RATE;
  if (drifting) steerAmt *= 0.5f;
  float speedFactor = max(0.4f, playerSpeed / MAX_SPEED);
  playerX += steerAmt * speedFactor;
  if (drifting) playerX += driftDir * 0.012f;

  int seg = ((int)playerZ / SEGMENT_LENGTH) % NUM_SEGMENTS;
  if (seg < 0) seg += NUM_SEGMENTS;
  float curvePull = trackCurve[seg] * 0.012f * (playerSpeed / MAX_SPEED);
  if (!offRoad) playerX -= curvePull;

  playerX = constrain(playerX, -1.5f, 1.5f);
  playerZ += playerSpeed * 8;

  checkItemPickup();
  updateAI();

  if (playerX < -1.15f || playerX > 1.15f) {
    if (playerSpeed > MAX_SPEED * 0.4f) {
      if (shieldActive) {
        shieldActive = false;
        playerSpeed *= 0.7f;
        playTone(500, 100);
      } else {
        state = CRASHED;
        crashTimer = CRASH_FRAMES;
        playerSpeed = 0;
        drifting = false;
        driftCharge = 0;
        boostFrames = 0;
        tone(BUZZER_PIN, 80, 400);
        vibrate(400, 255);
        return;
      }
    }
  }

  if (playerZ >= TRACK_LENGTH) {
    state = FINISHED;
    raceFinishMs = millis();
    playerWon = (aiZ < TRACK_LENGTH);
    unsigned long total = raceFinishMs - raceStartMs;
    if (playerWon && (bestTimeMs[currentTrack] == 0 || total < bestTimeMs[currentTrack])) {
      bestTimeMs[currentTrack] = total;
    }
    noTone(BUZZER_PIN);
    if (playerWon) {
      tone(BUZZER_PIN, 660, 120); delay(130);
      tone(BUZZER_PIN, 880, 120); delay(130);
      tone(BUZZER_PIN, 1320, 250);
      vibrate(600, 220);   // win celebration
    } else {
      tone(BUZZER_PIN, 300, 400); delay(420);
      tone(BUZZER_PIN, 200, 600);
    }
    return;
  }
}

void updateCrashed() {
  if (--crashTimer <= 0) {
    playerX = (playerX > 0) ? 0.8f : -0.8f;
    playerSpeed = MAX_SPEED * 0.3f;
    state = PLAYING;
  }
}

// =============== Sprite drawing ===============
// Each sprite is drawn at (cx, baseY) with given pixel height.
// baseY = ground line at this depth, so the sprite "stands" on the ground.

void drawSpriteTree(int cx, int baseY, int h) {
  if (h < 3) {
    display.drawPixel(cx, baseY - 1, SSD1306_WHITE);
    return;
  }
  int trunkH = h / 4;
  int crownH = h - trunkH;
  // Trunk
  display.drawFastVLine(cx, baseY - trunkH, trunkH, SSD1306_WHITE);
  // Crown (round-ish blob)
  int crownW = max(2, h / 3);
  display.fillCircle(cx, baseY - trunkH - crownH/2, crownW, SSD1306_WHITE);
}

void drawSpritePine(int cx, int baseY, int h) {
  if (h < 3) {
    display.drawPixel(cx, baseY - 1, SSD1306_WHITE);
    return;
  }
  // Triangle pine tree
  int w = max(2, h / 2);
  display.fillTriangle(cx, baseY - h, cx - w, baseY, cx + w, baseY, SSD1306_WHITE);
  // Trunk poking out below
  display.drawFastVLine(cx, baseY, 1, SSD1306_WHITE);
}

void drawSpriteCactus(int cx, int baseY, int h) {
  if (h < 3) {
    display.drawPixel(cx, baseY - 1, SSD1306_WHITE);
    return;
  }
  // Saguaro: vertical bar with two arms
  display.drawFastVLine(cx, baseY - h, h, SSD1306_WHITE);
  display.drawFastVLine(cx + 1, baseY - h, h, SSD1306_WHITE);
  // Arms
  int armY = baseY - (h * 2) / 3;
  int armW = max(1, h / 3);
  display.drawFastHLine(cx - armW, armY, armW, SSD1306_WHITE);
  display.drawFastVLine(cx - armW, armY - armW, armW, SSD1306_WHITE);
  display.drawFastHLine(cx + 2, armY + 1, armW, SSD1306_WHITE);
  display.drawFastVLine(cx + 2 + armW - 1, armY + 1 - armW, armW, SSD1306_WHITE);
}

void drawSpriteRock(int cx, int baseY, int h) {
  if (h < 2) {
    display.drawPixel(cx, baseY - 1, SSD1306_WHITE);
    return;
  }
  // Squat rounded blob
  int w = max(2, h);
  display.fillTriangle(cx - w, baseY,
                       cx + w, baseY,
                       cx,     baseY - h,
                       SSD1306_WHITE);
  // Rounded top
  display.drawPixel(cx - w + 1, baseY - 1, SSD1306_BLACK);
  display.drawPixel(cx + w - 1, baseY - 1, SSD1306_BLACK);
}

void drawSpritePole(int cx, int baseY, int h) {
  if (h < 3) {
    display.drawPixel(cx, baseY - 1, SSD1306_WHITE);
    return;
  }
  // Telephone pole
  display.drawFastVLine(cx, baseY - h, h, SSD1306_WHITE);
  // Crossbar near top
  int barY = baseY - h + 1;
  int barW = max(2, h / 4);
  display.drawFastHLine(cx - barW, barY, barW * 2 + 1, SSD1306_WHITE);
}

void drawSprite(uint8_t type, int cx, int baseY, int h) {
  switch (type) {
    case SPRITE_TREE:   drawSpriteTree(cx, baseY, h);   break;
    case SPRITE_PINE:   drawSpritePine(cx, baseY, h);   break;
    case SPRITE_CACTUS: drawSpriteCactus(cx, baseY, h); break;
    case SPRITE_ROCK:   drawSpriteRock(cx, baseY, h);   break;
    case SPRITE_POLE:   drawSpritePole(cx, baseY, h);   break;
  }
}

// =============== Per-track horizon ===============
void drawMountainsSpeedway() {
  // Low rolling hills
  for (int x = 0; x < SCREEN_WIDTH; x += 12) {
    display.drawTriangle(x, HORIZON_Y, x + 6, HORIZON_Y - 3, x + 12, HORIZON_Y, SSD1306_WHITE);
  }
}

void drawMountainsTwisty() {
  // Mesa / plateau silhouettes
  int xs[] = {0, 20, 35, 60, 80, 105, 128};
  int hs[] = {0, 6,  3,  8,  4,  7,    0};
  for (int i = 0; i < 6; i++) {
    int x1 = xs[i], x2 = xs[i+1], h1 = hs[i], h2 = hs[i+1];
    display.drawLine(x1, HORIZON_Y - h1, x2, HORIZON_Y - h2, SSD1306_WHITE);
    if (h1 > 0) display.drawFastVLine(x1, HORIZON_Y - h1, h1, SSD1306_WHITE);
    if (h2 > 0) display.drawFastVLine(x2, HORIZON_Y - h2, h2, SSD1306_WHITE);
  }
}

void drawMountainsHairpin() {
  // Tall jagged peaks
  int peakXs[] = {0, 14, 28, 44, 58, 75, 90, 105, 120, 128};
  int peakHs[] = {0, 10, 4,  14, 6,  12, 5,  16,  7,   0};
  for (int i = 0; i < 9; i++) {
    display.drawLine(peakXs[i],     HORIZON_Y - peakHs[i],
                     peakXs[i + 1], HORIZON_Y - peakHs[i + 1],
                     SSD1306_WHITE);
  }
}

void drawHorizon() {
  display.drawFastHLine(0, HORIZON_Y, SCREEN_WIDTH, SSD1306_WHITE);
  switch (currentTrack) {
    case 0: drawMountainsSpeedway(); break;
    case 1: drawMountainsTwisty();   break;
    case 2: drawMountainsHairpin();  break;
  }
}

// =============== Dirt stripes (motion ground) ===============
void drawDirtStripes() {
  // Diagonal stripes outside the road that scroll with playerZ.
  // Each stripe spans from horizon outward to the edges.
  int phase = ((int)playerZ / 30) % 8;   // step pattern as you move

  for (int y = HORIZON_Y + 1; y < SCREEN_HEIGHT; y += 2) {
    int depthRow = y - HORIZON_Y;
    int spacing  = 2 + depthRow / 4;       // wider spacing near camera

    // Pick stripe pixels: every `spacing` pixels, but offset by phase
    for (int x = 0; x < SCREEN_WIDTH; x++) {
      // Skip near the road area - only draw in dirt
      // We don't know exact road position here; draw thinly so road overlay covers
      if (((x + phase + depthRow) % spacing) == 0) {
        display.drawPixel(x, y, SSD1306_WHITE);
      }
    }
  }
}

// =============== Character sprites ===============
void drawKartBalanced(int cx, int cy, int lean) {
  display.fillTriangle(cx - 8 + lean, cy + 4,
                       cx + 8 + lean, cy + 4,
                       cx + lean,     cy - 6,
                       SSD1306_WHITE);
  display.fillRect(cx - 10 + lean, cy + 2, 3, 3, SSD1306_WHITE);
  display.fillRect(cx + 7 + lean,  cy + 2, 3, 3, SSD1306_WHITE);
}

void drawKartSpeedy(int cx, int cy, int lean) {
  display.fillTriangle(cx - 5 + lean, cy + 2,
                       cx + 5 + lean, cy + 2,
                       cx + lean,     cy - 8,
                       SSD1306_WHITE);
  display.fillRect(cx - 5 + lean, cy + 2, 11, 3, SSD1306_WHITE);
  display.drawFastHLine(cx - 7 + lean, cy + 6, 15, SSD1306_WHITE);
  display.drawPixel(cx - 7 + lean, cy + 5, SSD1306_WHITE);
  display.drawPixel(cx + 7 + lean, cy + 5, SSD1306_WHITE);
  display.fillRect(cx - 8 + lean, cy + 3, 2, 2, SSD1306_WHITE);
  display.fillRect(cx + 6 + lean, cy + 3, 2, 2, SSD1306_WHITE);
}

void drawKartDrifter(int cx, int cy, int lean) {
  display.fillRect(cx - 6 + lean, cy - 4, 12, 8, SSD1306_WHITE);
  display.drawPixel(cx - 6 + lean, cy - 5, SSD1306_WHITE);
  display.drawPixel(cx + 5 + lean, cy - 5, SSD1306_WHITE);
  display.fillRect(cx - 11 + lean, cy + 1, 4, 4, SSD1306_WHITE);
  display.fillRect(cx + 7 + lean,  cy + 1, 4, 4, SSD1306_WHITE);
  display.drawFastHLine(cx - 4 + lean, cy - 6, 9, SSD1306_WHITE);
}

void drawCharacterKart(int charIdx, int cx, int cy, int lean) {
  switch (charIdx) {
    case 0: drawKartBalanced(cx, cy, lean); break;
    case 1: drawKartSpeedy(cx, cy, lean);   break;
    case 2: drawKartDrifter(cx, cy, lean);  break;
  }
}

// =============== Main road + sprite rendering ===============
// Track per-segment screen positions so sprites can be projected to match.
// We project each segment as before, then draw any sprite whose Z falls in that segment.

struct ProjRow {
  int screenY;
  int centerX;
  int width;
};

ProjRow projRows[DRAW_DISTANCE];

void drawRoadAndSprites() {
  int baseSeg = (int)(playerZ / SEGMENT_LENGTH);
  float segOffset = fmodf(playerZ, SEGMENT_LENGTH) / SEGMENT_LENGTH;

  float xOffset  = 0;
  float dxOffset = 0;
  int prevY = -1;
  int prevX = SCREEN_WIDTH / 2;
  int prevW = 0;

  // First pass: project + draw road
  for (int n = 1; n < DRAW_DISTANCE; n++) {
    float zDist = (n + (1.0f - segOffset)) * SEGMENT_LENGTH;
    float scale = (float)CAMERA_DEPTH / zDist;
    int screenY = HORIZON_Y + (int)((SCREEN_HEIGHT - HORIZON_Y) * (1.0f - (float)n / DRAW_DISTANCE));
    int width = (int)(scale * ROAD_WIDTH);
    if (width < 4) width = 4;
    if (width > SCREEN_WIDTH * 4) width = SCREEN_WIDTH * 4;

    int segIdx = (baseSeg + n) % NUM_SEGMENTS;
    if (segIdx < 0) segIdx += NUM_SEGMENTS;
    dxOffset += trackCurve[segIdx] * 0.05f;
    xOffset  += dxOffset;
    if (xOffset > 200)  xOffset = 200;
    if (xOffset < -200) xOffset = -200;

    int centerX = SCREEN_WIDTH / 2
                + (int)(xOffset * 0.4f)
                - (int)(playerX * width * 0.5f);

    projRows[n].screenY = screenY;
    projRows[n].centerX = centerX;
    projRows[n].width   = width;

    if (prevY >= 0) {
      int xL  = centerX - width / 2;
      int xR  = centerX + width / 2;
      int pxL = prevX - prevW / 2;
      int pxR = prevX + prevW / 2;

      display.drawLine(xL, screenY, pxL, prevY, SSD1306_WHITE);
      display.drawLine(xR, screenY, pxR, prevY, SSD1306_WHITE);
      if (((baseSeg + n) % 4) < 2) {
        display.drawLine(centerX, screenY, prevX, prevY, SSD1306_WHITE);
      }

      int absSegIdx = baseSeg + n;
      if (absSegIdx >= NUM_SEGMENTS - 2 && absSegIdx <= NUM_SEGMENTS) {
        for (int x = xL; x < xR; x += 6) {
          display.drawFastHLine(x, screenY, 3, SSD1306_WHITE);
        }
      }

      for (int k = 0; k < NUM_ITEMS; k++) {
        if (itemTaken[k]) continue;
        int itemSeg = itemPositions[k] / SEGMENT_LENGTH;
        if (itemSeg == absSegIdx) {
          int sz = max(2, width / 12);
          display.drawRect(centerX - sz/2, screenY - sz, sz, sz, SSD1306_WHITE);
          display.drawLine(centerX - sz/2, screenY - sz, centerX + sz/2, screenY, SSD1306_WHITE);
        }
      }

      if (aiZ > playerZ) {
        int aiAbsSeg = (int)(aiZ / SEGMENT_LENGTH);
        if (aiAbsSeg == absSegIdx) {
          int sz = max(3, width / 8);
          display.fillRect(centerX - sz/2, screenY - sz, sz, sz, SSD1306_WHITE);
        }
      }
    }
    prevY = screenY;
    prevX = centerX;
    prevW = width;
  }

  // Second pass: draw sprites - find which row they project to
  for (int s = 0; s < numSprites; s++) {
    int spriteZ = sprites[s].z;
    int relZ = spriteZ - (int)playerZ;
    if (relZ < SEGMENT_LENGTH) continue;          // behind or under camera
    if (relZ > DRAW_DISTANCE * SEGMENT_LENGTH) continue;  // too far

    // Map relZ to a draw row n (1..DRAW_DISTANCE-1)
    int n = relZ / SEGMENT_LENGTH;
    if (n < 1 || n >= DRAW_DISTANCE) continue;

    int screenY = projRows[n].screenY;
    int centerX = projRows[n].centerX;
    int width   = projRows[n].width;
    if (width < 4) continue;

    // Sprite x position: centered around road, offset by side*roadWidth/2
    int spriteX = centerX + (int)(sprites[s].side * width * 0.5f);
    if (spriteX < -10 || spriteX > SCREEN_WIDTH + 10) continue;

    // Sprite height scales with road width (perspective)
    int spriteH = max(1, width / 10);
    if (spriteH > 20) spriteH = 20;

    drawSprite(sprites[s].type, spriteX, screenY, spriteH);
  }
}

void drawPlayer() {
  int cx = SCREEN_WIDTH / 2;
  int cy = SCREEN_HEIGHT - 8;
  sensors_event_t event;
  accel.getEvent(&event);
  int lean = constrain((int)(event.acceleration.x * 0.6f), -5, 5);
  if (drifting) lean += driftDir * 3;

  drawCharacterKart(currentCharacter, cx, cy, lean);

  if (boostFrames > 0 || itemBoostFrames > 0) {
    if ((millis() / 50) % 2) {
      display.drawLine(cx - 3 + lean, cy + 5, cx - 5 + lean, cy + 9, SSD1306_WHITE);
      display.drawLine(cx + 3 + lean, cy + 5, cx + 5 + lean, cy + 9, SSD1306_WHITE);
    }
  }
}

void drawHUD() {
  display.setTextSize(1);
  display.setTextColor(SSD1306_WHITE);

  unsigned long elapsed = (state == FINISHED) ? (raceFinishMs - raceStartMs)
                                              : (millis() - raceStartMs);
  display.setCursor(2, 2);
  unsigned int sec = elapsed / 1000;
  unsigned int ms  = (elapsed % 1000) / 10;
  display.print(sec);
  display.print(".");
  if (ms < 10) display.print("0");
  display.print(ms);

  int sp = (int)((playerSpeed / MAX_SPEED) * 100);
  display.setCursor(SCREEN_WIDTH - 18, 2);
  display.print(sp);

  int barY = 12;
  display.drawRect(2, barY, SCREEN_WIDTH - 4, 5, SSD1306_WHITE);
  int playerDot = 3 + (int)((playerZ / (float)TRACK_LENGTH) * (SCREEN_WIDTH - 6));
  int aiDot     = 3 + (int)((aiZ     / (float)TRACK_LENGTH) * (SCREEN_WIDTH - 6));
  if (playerDot > SCREEN_WIDTH - 4) playerDot = SCREEN_WIDTH - 4;
  if (aiDot     > SCREEN_WIDTH - 4) aiDot     = SCREEN_WIDTH - 4;
  display.fillRect(playerDot - 1, barY + 1, 3, 3, SSD1306_WHITE);
  display.drawPixel(aiDot,     barY + 2, SSD1306_WHITE);
  display.drawPixel(aiDot - 1, barY + 2, SSD1306_WHITE);
  display.drawPixel(aiDot + 1, barY + 2, SSD1306_WHITE);

  if (heldItem != 0) {
    display.drawRect(2, SCREEN_HEIGHT - 10, 20, 8, SSD1306_WHITE);
    display.setCursor(4, SCREEN_HEIGHT - 9);
    if      (heldItem == ITEM_BOOST)  display.print(F("BST"));
    else if (heldItem == ITEM_SHIELD) display.print(F("SHD"));
    else if (heldItem == ITEM_SLOWMO) display.print(F("SLO"));
  }
  if (slowMoFrames > 0) {
    display.setCursor(SCREEN_WIDTH/2 - 12, 2);
    display.print(F("SLOW"));
  }
}

void drawTrackSelect() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(30, 2);
  display.print(F("SELECT TRACK"));
  display.drawFastHLine(0, 12, SCREEN_WIDTH, SSD1306_WHITE);

  for (int i = 0; i < 3; i++) {
    int y = 18 + i * 14;
    if (i == trackMenuSelection) {
      display.fillRect(0, y - 2, SCREEN_WIDTH, 12, SSD1306_WHITE);
      display.setTextColor(SSD1306_BLACK);
    } else {
      display.setTextColor(SSD1306_WHITE);
    }
    display.setCursor(4, y);
    display.print(trackNames[i]);
    if (bestTimeMs[i] > 0) {
      display.setCursor(70, y);
      display.print(bestTimeMs[i] / 1000);
      display.print(".");
      unsigned int ms = (bestTimeMs[i] % 1000) / 10;
      if (ms < 10) display.print("0");
      display.print(ms);
      display.print("s");
    }
  }
  display.setTextColor(SSD1306_WHITE);
  display.display();
}

void drawCharSelect() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(1);
  display.setCursor(20, 2);
  display.print(F("SELECT CHARACTER"));
  display.drawFastHLine(0, 12, SCREEN_WIDTH, SSD1306_WHITE);

  int previewCx = 28;
  int previewCy = 38;
  display.drawRect(2, 16, 52, 42, SSD1306_WHITE);
  drawCharacterKart(charMenuSelection, previewCx, previewCy, 0);

  const Character& c = CHARACTERS[charMenuSelection];
  display.setCursor(60, 18);
  display.print(c.name);

  const char* labels[3] = {"SPD", "ACC", "DRF"};
  int values[3] = {c.spdBar, c.accBar, c.drfBar};
  for (int i = 0; i < 3; i++) {
    int y = 30 + i * 9;
    display.setCursor(60, y);
    display.print(labels[i]);
    for (int t = 0; t < 5; t++) {
      int bx = 80 + t * 8;
      if (t < values[i]) display.fillRect(bx, y, 6, 6, SSD1306_WHITE);
      else               display.drawRect(bx, y, 6, 6, SSD1306_WHITE);
    }
  }

  int arrY = 60;
  if (charMenuSelection > 0) {
    display.fillTriangle(8, arrY, 14, arrY - 3, 14, arrY + 3, SSD1306_WHITE);
  }
  if (charMenuSelection < NUM_CHARACTERS - 1) {
    display.fillTriangle(48, arrY, 42, arrY - 3, 42, arrY + 3, SSD1306_WHITE);
  }
  display.display();
}

void drawCountdown() {
  display.clearDisplay();
  drawHorizon();
  drawDirtStripes();
  drawRoadAndSprites();
  drawPlayer();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(3);
  display.setCursor(SCREEN_WIDTH/2 - 8, SCREEN_HEIGHT/2 - 12);
  if (countdownNum >= 1) {
    display.print(countdownNum);
  } else {
    display.setTextSize(2);
    display.setCursor(SCREEN_WIDTH/2 - 18, SCREEN_HEIGHT/2 - 8);
    display.print(F("GO!"));
  }
  display.display();
}

void drawPlaying() {
  display.clearDisplay();
  drawHorizon();
  drawDirtStripes();
  drawRoadAndSprites();
  drawPlayer();
  drawHUD();
  display.display();
}

void drawCrashed() {
  display.clearDisplay();
  drawHorizon();
  drawDirtStripes();
  drawRoadAndSprites();
  drawPlayer();
  drawHUD();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(2);
  display.setCursor(20, 24);
  display.print(F("CRASH!"));
  display.display();
}

void drawFinished() {
  display.clearDisplay();
  display.setTextColor(SSD1306_WHITE);
  display.setTextSize(2);
  display.setCursor(8, 4);
  display.print(playerWon ? F("WIN!") : F("LOSE"));

  unsigned long total = raceFinishMs - raceStartMs;
  display.setTextSize(1);
  display.setCursor(8, 26);
  display.print(F("Time: "));
  display.print(total / 1000);
  display.print(".");
  unsigned int ms = (total % 1000) / 10;
  if (ms < 10) display.print("0");
  display.print(ms);
  display.print("s");

  if (bestTimeMs[currentTrack] > 0) {
    display.setCursor(8, 38);
    display.print(F("Best: "));
    display.print(bestTimeMs[currentTrack] / 1000);
    display.print(".");
    unsigned int bms = (bestTimeMs[currentTrack] % 1000) / 10;
    if (bms < 10) display.print("0");
    display.print(bms);
    display.print("s");
  }
  display.setCursor(8, 54);
  display.print(F("click to retry"));
  display.display();
}

// =============== Setup / Loop ===============
void setup() {
  Serial.begin(115200);
  delay(500);

  pinMode(JOY_BTN_PIN, INPUT_PULLUP);
  pinMode(BUZZER_PIN, OUTPUT);
  pinMode(VIBRO_PIN, OUTPUT);

  randomSeed(analogRead(A2) ^ analogRead(A3) ^ micros());

  if (!display.begin(SSD1306_SWITCHCAPVCC, OLED_ADDR)) {
    Serial.println(F("OLED failed"));
    while (true) delay(100);
  }
  display.clearDisplay();
  display.display();

  if (!accel.begin()) {
    Serial.println(F("ADXL343 failed"));
    while (true) delay(100);
  }
  accel.setRange(ADXL343_RANGE_4_G);

  strip.begin();
  strip.setBrightness(40);
  strip.clear();
  strip.show();

  generateTrack(currentTrack);
  applyCharacter(currentCharacter);
}

void loop() {
  static unsigned long lastFrame = 0;
  unsigned long now = millis();
  if (now - lastFrame < FRAME_MS) return;
  lastFrame = now;

  switch (state) {
    case TRACK_SELECT: {
      float tx = -readTiltX();
      static unsigned long lastScroll = 0;
      if (millis() - lastScroll > 250) {
        if (tx > 2.0f) {
          trackMenuSelection = (trackMenuSelection + 1) % 3;
          lastScroll = millis();
          playTone(600, 50);
        } else if (tx < -2.0f) {
          trackMenuSelection = (trackMenuSelection + 2) % 3;
          lastScroll = millis();
          playTone(600, 50);
        }
      }
      if (clickEdge()) {
        currentTrack = trackMenuSelection;
        generateTrack(currentTrack);
        state = CHAR_SELECT;
        charMenuSelection = currentCharacter;
        playTone(800, 60);
      }
      drawTrackSelect();
      break;
    }

    case CHAR_SELECT: {
      float tx = -readTiltX();
      static unsigned long lastCharScroll = 0;
      if (millis() - lastCharScroll > 250) {
        if (tx > 2.0f) {
          charMenuSelection = (charMenuSelection + 1) % NUM_CHARACTERS;
          lastCharScroll = millis();
          playTone(600, 50);
        } else if (tx < -2.0f) {
          charMenuSelection = (charMenuSelection + NUM_CHARACTERS - 1) % NUM_CHARACTERS;
          lastCharScroll = millis();
          playTone(600, 50);
        }
      }
      if (clickEdge()) {
        currentCharacter = charMenuSelection;
        startCountdown();
      }
      drawCharSelect();
      break;
    }

    case COUNTDOWN:
      updateCountdown();
      drawCountdown();
      break;

    case PLAYING:
      updatePlaying();
      if (state == PLAYING) updateEngineSound();
      drawPlaying();
      break;

    case CRASHED:
      updateCrashed();
      drawCrashed();
      break;

    case FINISHED:
      if (clickEdge()) state = TRACK_SELECT;
      drawFinished();
      break;
  }
  updateVibro();
  updatePixels();
}
